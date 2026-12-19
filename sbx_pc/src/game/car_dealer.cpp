// The type 2 mode's car dealer screen, where a car is bought: its state
// machine's handlers, pages and transitions (--native_car_screens, set in
// car_list.cpp). Its blocks are found through globals on every call: the
// pages ([kDealerPages], a ScreenPages), its two menus and its data
// ([kCarDealer], car_makers.h's CarDealerList).

#include <algorithm>
#include <cstring>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_makers.h"
#include "game/car_screens.h"
#include "game/car_spec.h"
#include "game/career.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/race_screens.h"
#include "game/stand_models.h"
#include "game/tuning_screen.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "hooks/native_calls.h"
#include "game/units.h"

SBX_SETTING_DECLARE(bool, native_car_screens);
SBX_SETTING_DECLARE(bool, native_front_end);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using base::TruncateToInt32;

bool On() { return SBX_GET(native_car_screens); }

// [each] the screen's blocks.
constexpr uint32_t kDealerPages = 0x826C7E90;  // ScreenPages
constexpr uint32_t kCarDealer = 0x826C7E9C;    // CarDealerList

// The dealer's UI movie and its asset.
constexpr uint32_t kDealerMovie = 4;
constexpr uint32_t kDealerMovieAsset = 22554;

// The pages and steps (CarDealer::UpdatePage's and Update's tables).
enum Page { kCarPage = 2 };
enum Step { kLeaveStep = 10, kCarStep = 11, kCloseStep = 20 };

// The messages the pages post to the mode.
constexpr uint32_t kUnloadMessage = 9;
constexpr uint32_t kDoneMessage = 50;

ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kDealerPages)); }
CarDealerList* Dealer() { return At<CarDealerList>(*At<u32_be>(kCarDealer)); }

// Its UI movie, by its id (UiMovies' table, sub_8211B5C0), as the dealer's
// functions find it on every call.
UiMovie* Movie() { return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kDealerMovie))); }

// The busy sign's named animations: shown, looping, hidden.
constexpr int32_t kBusyShow = 80;
constexpr int32_t kBusyLoop = 79;
constexpr int32_t kBusyHide = 81;

void Play(Guest& g, UiMovie* movie, int32_t named) { UiMoviePlayNamed(g, movie, named, 0, 0, 0, 0); }

}  // namespace

// VirtualAlloc and VirtualFree (sub_82292DD8, sub_82292D70) go through
// AllocPages and FreePages.

void CarDealerPage0(Guest& g);
void CarDealerPage1(Guest& g, MessageDispatcher* mode);
void CarDealerPage2(Guest& g, MessageDispatcher* mode);
void CarDealerPage3(Guest& g, MessageDispatcher* mode);
void CarDealerPage4(MessageDispatcher* mode);
void CarDealerPage5(MessageDispatcher* mode);
void CarDealerReloadStandModel(Guest& g);

namespace {

constexpr uint32_t kDealerMenu = 0x826C7E94;    // [it] the first menu (a MenuList)
constexpr uint32_t kDealerMenu2 = 0x826C7E98;   // [it] the second menu
constexpr uint32_t kDialogMovie = 16;
constexpr uint32_t kSpecSheetData = 0x826C7F14;  // [it] a SpecSheetData

// The machine's states the handlers move to (InitStates' table): 1 opens
// the movie, 4 starts the screen, 9 waits for the mode.
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateClosed = 7;
constexpr uint32_t kStateWait = 9;
constexpr uint32_t kStateFirstRace = 10;
constexpr uint32_t kStateDestroyedBusy = 14;
constexpr uint32_t kStateDestroyedEmpty = 20;

// The messages the handlers post to the mode.
constexpr uint32_t kCloseMessage = 4;
constexpr uint32_t kLeaveMessage = 6;

// The cars BuildLists tests against the save's unlock bits.
constexpr int32_t kCarIds = 72;
constexpr uint32_t kEntryBytes = 8448;  // The spec, its car id and its color.
// A dealer's day shown at most.
constexpr int32_t kMostDays = 999;

// CheckLimits' four limits on the spec (displacement and three of words_72).
constexpr uint32_t kMostDisplacement = 2000;
constexpr uint32_t kMostWord1 = 4700;
constexpr uint32_t kMostWord2 = 2000;
constexpr uint32_t kMostWord3 = 1700;
// words_72's price word.
constexpr uint32_t kPriceWord = 8;
// The swatches shown at most.
constexpr int32_t kSwatchesShown = 9;

const CarSpec* EntrySpec(uint32_t entry) { return At<CarSpec>(entry); }

// The entry shown: the list's entry at first + offset.
uint32_t ShownEntry(const CarDealerList* dealer) {
  return *guest::Element<u32_be>(dealer->entries, uint32_t(dealer->first + dealer->offset));
}

// Frees both lists, the dealer found again for each.
void FreeLists(Guest& g) {
  while (Dealer()->lists[0].count != 0) {
    CarEntryList& list = Dealer()->lists[0];
    list.count = list.count - 1;
    FreePages(g, list.entries[list.count]);
  }
  while (Dealer()->lists[1].count != 0) {
    CarEntryList& list = Dealer()->lists[1];
    list.count = list.count - 1;
    FreePages(g, list.entries[list.count]);
  }
}

}  // namespace

// CarDealer::CheckLimits (sub_8217F1A8): the plate editor's data told the
// car is new (a random plate) and whether its spec is within the limits.
void CarDealerCheckLimits() {
  const CarSpec* spec = EntrySpec(ShownEntry(Dealer()));
  PlateEditorData* plate = At<PlateEditorData>(*At<u32_be>(kPlateEditorData));
  plate->random_plate = 1;
  const SpecBlock2& block = spec->block2;
  const bool fits = uint32_t(block.displacement) <= kMostDisplacement &&
                    uint32_t(block.words_72[1]) <= kMostWord1 &&
                    uint32_t(block.words_72[2]) <= kMostWord2 &&
                    uint32_t(block.words_72[3]) <= kMostWord3;
  plate->fits_limits = fits ? 1 : 0;
}

// CarDealer::BuildLists (sub_8217F2A0): the save's figures copied, then each
// unlocked car's spec added to the list its list byte names (others freed).
// The unlock bits are read from the save each time, so unlock_cut_cars' bits
// count.
void CarDealerBuildLists(Guest& g) {
  const SaveData* save = SaveDataOf(0);
  // The player's name record: the save's +8 to +27.
  const u32_be* name = reinterpret_cast<const u32_be*>(&save->unknown_8);
  for (int i = 0; i < 5; i++) {
    Dealer()->player_name[i] = name[i];
  }
  const int32_t day = save->day;
  Dealer()->money = int32_t(save->unknown_6116);
  Dealer()->weekday = day - (day / 7) * 7;
  Dealer()->day = day > kMostDays ? kMostDays : day;
  Dealer()->garage_count = int32_t(save->garage.list.count);
  Dealer()->garage_slots = save->garage.unknown_98412;
  Dealer()->garage_empty = int32_t(save->garage.list.count) > 0 ? 0 : 1;
  for (int32_t id = 0; id < kCarIds; id++) {
    const u32_be& bits = *guest::Element<u32_be>(AddressOf(&save->car_unlocks), uint32_t(id >> 5));
    if ((bits & (1u << (id & 31))) == 0) {
      continue;
    }
    const uint32_t entry = AllocPages(g, kEntryBytes);
    At<CarDealerEntry>(entry)->car_id = uint32_t(id);
    g.Call(sub_8258CB90, entry, AddressOf(CarSpecOf(uint32_t(id))), uint32_t(sizeof(CarSpec)));  // memcpy
    const int8_t list = int8_t(EntrySpec(entry)->block2.uses_car0_parts);
    if (list == 0 || list == 1) {
      CarEntryList& to = Dealer()->lists[list];
      const uint32_t n = to.count;
      to.count = n + 1;
      *guest::Element<u32_be>(AddressOf(to.entries), n) = entry;
    } else {
      FreePages(g, entry);
    }
  }
}

// CarDealer::StartFirstRace (sub_8217EBD8): with an empty garage, leaving
// starts the career's first race: no movies, the race mode next, the save's
// race set up (sub_821143B8, then Race::SetUp, sub_82115F18, with no
// rival). The original's frame is kept: SetUp builds records on the stack
// below it.
void CarDealerStartFirstRace(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  BootMovies* movies = At<BootMovies>(kBootMovies);
  for (u32_be& movie : movies->movies) {
    movie = BootMovies::kEnd;
  }
  movies->index = 0;
  movies->skippable = 1;
  movies->movies[0] = 0;
  movies->next_mode = ModeTypes::kRace;
  g.Call(sub_821143B8, SaveDataOf(0), 0u, 0u);
  race_setup::SetUp(g, SaveDataOf(0), -1);
}

// CarDealer::Leave (sub_8217F6B0): the first race with an empty garage, else
// message 6 to the mode.
void CarDealerLeave(Guest& g, FrontEndScreen* screen, MessageDispatcher* mode) {
  if (Dealer()->garage_empty != 0) {
    screen->machine.state = kStateFirstRace;
    CarDealerStartFirstRace(g);
    return;
  }
  screen->machine.state = kStateWait;
  QueueMessage(mode, kLeaveMessage);
}

// CarDealer::Create (sub_8217EC58): the pages, two menus and the data
// allocated; the movie opened at once or after loading.
void CarDealerCreate(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kDealerPages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->page = 0;
  pages->next = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;
  for (const uint32_t global : {kDealerMenu, kDealerMenu2}) {
    const uint32_t menu = AllocPages(g, sizeof(MenuList));
    *At<u32_be>(global) = menu;
    if (menu != 0) {
      At<MenuList>(menu)->enabled = 0;
      At<MenuList>(menu)->unknown_60 = 0;
    }
  }
  const uint32_t dealer = AllocPages(g, sizeof(CarDealerList));
  *At<u32_be>(kCarDealer) = dealer;
  At<CarDealerList>(dealer)->unknown_0 = 0;
  At<CarDealerList>(dealer)->busy_shown = 0;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpen : kStateWait;
}

// CarDealer::Destroy (sub_8217ED60): the state set by the data's flags, the
// first menu released (MenuList::Release, sub_82209958) and the blocks freed
// (the second menu's global is left as it was).
void CarDealerDestroy(Guest& g, FrontEndScreen* screen) {
  const CarDealerList* dealer = Dealer();
  if (dealer->unknown_8 != 0) {
    screen->machine.state = kStateDestroyedBusy;
  } else if (dealer->garage_empty != 0) {
    screen->machine.state = kStateDestroyedEmpty;
  }
  g.Call(sub_82209958, *At<u32_be>(kDealerMenu));
  FreePages(g, *At<u32_be>(kDealerPages));
  FreePages(g, *At<u32_be>(kDealerMenu));
  FreePages(g, *At<u32_be>(kDealerMenu2));
  FreePages(g, *At<u32_be>(kCarDealer));
  *At<u32_be>(kDealerPages) = 0;
  *At<u32_be>(kDealerMenu) = 0;
  *At<u32_be>(kCarDealer) = 0;
}

// CarDealer::WaitForLoad (sub_8217EE10): once movie 4 has loaded, state 9
// (opened at start) or 4.
void CarDealerWaitForLoad(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kDealerMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateWait : kStateStart;
  }
}

// CarDealer::Unload (sub_8217F5A8): the lists and the swatch records freed,
// the movie's animations finished, and the movie deleted when asked.
void CarDealerUnload(Guest& g, FrontEndScreen* screen) {
  FreeLists(g);
  while (Dealer()->swatches.count != 0) {
    SwatchList& list = Dealer()->swatches;
    list.count = list.count - 1;
    FreePages(g, list.colors[list.count]);
  }
  UiMovieFinishAll(g, Movie());
  if (screen->deletes_movie != 0) {
    UiMoviesDelete(g, kDealerMovie);
    screen->movie_loaded = 0;
  }
}

// CarDealer::Close (sub_8217F728): state 7, the movie finished and deleted,
// the lists freed, message 4 to the mode.
void CarDealerClose(Guest& g, FrontEndScreen* screen, MessageDispatcher* mode) {
  screen->machine.state = kStateClosed;
  UiMovieFinishAll(g, Movie());
  UiMoviesDelete(g, kDealerMovie);
  FreeLists(g);
  QueueMessage(mode, kCloseMessage);
}

// CarDealer::OnYes (sub_8217F858): the answer kept; for the purchase the
// price is paid and the money text (scene 15's child 9) set again.
void CarDealerOnYes(Guest& g) {
  Dealer()->answered_yes = 1;
  CarDealerList* dealer = Dealer();
  if (dealer->dialog != 2) {
    return;
  }
  UiMovie* movie = Movie();
  dealer->money = int32_t(uint32_t(dealer->money) - EntrySpec(ShownEntry(dealer))->block2.words_72[kPriceWord]);
  g.Call(sub_8211C908, movie, 15, 9, uint32_t(Dealer()->money));  // UiMovie::SetNumberText
}

// CarDealer::SetKindBar (sub_82180048) and SetColorBar (sub_82180620): the
// bar node's y (scene 8 or 26, child 0) set to the value.
void CarDealerSetKindBar(int32_t value) { UiMovieFindNode(Movie(), 8, 0)->y = float(value); }
void CarDealerSetColorBar(int32_t value) { UiMovieFindNode(Movie(), 26, 0)->y = float(value); }

// CarDealer::SetScrollArrows (sub_82180C80): scene 7's arrows (children 3
// and 4): up unless on the first row, down unless the last four are shown.
void CarDealerSetScrollArrows(int32_t first, int32_t count) {
  UiMovie* movie = Movie();
  MovieNode* up = UiMovieFindNode(movie, 7, 3);
  MovieNode* down = UiMovieFindNode(movie, 7, 4);
  if (first == 0) {
    up->visible = 0;
    down->visible = 1;
    return;
  }
  up->visible = 1;
  down->visible = first + 4 == count ? 0 : 1;
}

// CarDealer::SetPrompts (sub_821809E0): scene 16's three button prompts,
// each an icon and a label text (-1 in either hides the prompt). Answers
// the last label node's address (the original's r3).
uint32_t CarDealerSetPrompts(const int32_t (&icons)[3], const int32_t (&labels)[3]) {
  UiMovie* movie = Movie();
  uint32_t last = 0;
  for (int32_t i = 0; i < 3; i++) {
    MovieGroup* prompt = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 16, i));
    const int32_t child = prompt->first_child;
    MovieTextNode* icon = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 16, child));
    const int32_t label_child = child + 1;
    MovieTextNode* label = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 16, label_child));
    last = AddressOf(label);
    if (icons[i] != -1 && labels[i] != -1) {
      icon->node.visible = 1;
      label->node.visible = 1;
      icon->text_id = uint32_t(icons[i]);
      label->text_id = uint32_t(labels[i]);
    } else {
      icon->node.visible = 0;
      label->node.visible = 0;
    }
  }
  return last;
}

// CarDealer::SetNameTexts (sub_82180278): the live scene's maker (string
// 1935 + the name byte) and the car's two names (1647 and 1719 + its id).
void CarDealerSetNameTexts(Guest& g, uint32_t car_id, uint32_t name_byte) {
  UiMovie* movie = Movie();
  g.Call(sub_8211C3C8, movie, -1, 20, uint64_t(name_byte) + 1935);  // UiMovie::SetText
  g.Call(sub_8211C3C8, movie, -1, 21, uint64_t(car_id) + 1647);
  g.Call(sub_8211C3C8, movie, -1, 22, uint64_t(car_id) + 1719);
}

// CarDealer::SetPriceTexts (sub_82180308): scene 19's price (a number and
// string 528 with it) and string 436.
void CarDealerSetPriceTexts(Guest& g, uint32_t price) {
  UiMovie* movie = Movie();
  g.Call(sub_8211C908, movie, 19, 2, price);  // UiMovie::SetNumberText
  g.Call(sub_8211C3C8, movie, 19, 3, 436);    // UiMovie::SetText
  g.Call(sub_8211C3C8, movie, 19, 4, 528, price);
}

// CarDealer::SetSpecTexts (sub_82180398) and GarageScreen::ShowSpecTexts
// (sub_821913A8): scene 18's spec texts.
void ShowSpecTexts(Guest& g, UiMovie* movie, const DealerSpecTexts* texts) {
  auto set = [&](uint32_t child, uint64_t string) { g.Call(sub_8211C3C8, movie, 18, child, string); };
  auto number = [&](uint32_t child, uint32_t value) { g.Call(sub_8211C3C8, movie, 18, child, 8, value); };
  set(5, uint64_t(texts->layout) + 422);
  set(6, uint64_t(texts->turbo) + 427);
  number(7, texts->displacement);
  number(8, units::ShownWeight(texts->value_8));
  number(11, units::ShownPower(uint32_t(int32_t(texts->value_16))));
  g.Call(sub_8211C3C8, movie, 18, 12, 437, FloatArgument(float(units::ShownTorque(texts->value_20))));
  set(9, 439);
  set(10, 441);
  set(13, 438);
  set(14, 440);
}

// CarDealer::ShowCarInfo (sub_821804D0): the list's entry's spec, names and
// price texts.
void CarDealerShowCarInfo(Guest& g, uint32_t index) {
  const uint32_t entry = *guest::Element<u32_be>(Dealer()->entries, index);
  const CarSpec* spec = EntrySpec(entry);
  const SpecBlock2& block = spec->block2;
  DealerSpecTexts texts;
  texts.layout = block.unknown_130;
  texts.turbo = block.turbo != 0 ? 1 : 0;
  texts.value_8 = block.words_72[0];
  texts.displacement = block.displacement;
  texts.value_16 = TruncateToInt32(double(float(block.unknown_12)));
  texts.value_20 = float(block.unknown_20);
  ShowSpecTexts(g, Movie(), &texts);
  CarDealerSetNameTexts(g, At<CarDealerEntry>(entry)->car_id, block.unknown_129);
  CarDealerSetPriceTexts(g, block.words_72[kPriceWord]);
}

// Swatch::SetColor (sub_8217F160): the swatch row's pill (its child 2) gets
// the record's color.
void CarDealerSetSwatchColor(MovieGroup* row, const SwatchRecord* record) {
  constexpr uint32_t kPill = 2;
  MovieNode* pill = Child(row, kPill);
  pill->red = record->red;
  pill->green = record->green;
  pill->blue = record->blue;
}

// CarDealer::ShowSwatches (sub_82180570): scene 26's swatches (at most 9)
// colored from the swatch list, starting at the colors menu's first row
// shown (Swatch::SetColor, sub_8217F160, wrapped by hooks/paint_swatches).
void CarDealerShowSwatches(Guest& g) {
  UiMovie* movie = Movie();
  const MovieGroup* swatches = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 26, 1));
  const int32_t count = std::min(int32_t(Dealer()->swatches.count), kSwatchesShown);
  const uint32_t first = At<MenuList>(*At<u32_be>(kDealerMenu))->unknown_4[0];
  for (int32_t i = 0; i < count; i++) {
    MovieNode* node = UiMovieFindNode(movie, 26, swatches->first_child + i);
    const uint32_t record = *guest::Element<u32_be>(AddressOf(Dealer()->swatches.colors), first + uint32_t(i));
    g.Call(sub_8217F160, node, record);
  }
}

// CarDealer::ShowDriveDialog (sub_82180840): the dialog movie's (16) cursor
// on yes, its question (string 97 with string 21 and the car's names) and
// its yes and no buttons (strings 2 and 3, scene 1's children 3 and 4).
void CarDealerShowDriveDialog(Guest& g) {
  UiMovie* movie = FindMovie(kDialogMovie);
  const CarDealerList* dealer = Dealer();
  const uint32_t entry = ShownEntry(dealer);
  movie->cursor = 0;
  const uint64_t car_id = At<CarDealerEntry>(entry)->car_id;
  const uint64_t maker = uint64_t(EntrySpec(entry)->block2.unknown_129) + 1935;
  MovieNode* question = UiMovieFindNode(movie, -1, 0);
  MovieNode* yes = UiMovieFindNode(movie, 1, 3);
  MovieNode* no = UiMovieFindNode(movie, 1, 4);
  g.Call(sub_8211C9B0, movie, question, 97, 21, maker, car_id + 1647, car_id + 1719);  // UiMovie::SetNodeText
  g.Call(sub_8211C9B0, movie, yes, 2);
  g.Call(sub_8211C9B0, movie, no, 3);
}

// CarDealer::ShowFirstCarDialog (sub_82180930): the dialog movie's cursor on
// no, string 28 and the yes and no buttons.
void CarDealerShowFirstCarDialog(Guest& g) {
  UiMovie* movie = FindMovie(kDialogMovie);
  movie->cursor = 1;
  MovieNode* question = UiMovieFindNode(movie, -1, 0);
  MovieNode* yes = UiMovieFindNode(movie, 1, 3);
  MovieNode* no = UiMovieFindNode(movie, 1, 4);
  g.Call(sub_8211C9B0, movie, question, 28);  // UiMovie::SetNodeText
  g.Call(sub_8211C9B0, movie, yes, 2);
  g.Call(sub_8211C9B0, movie, no, 3);
}

// HelpLine::Set (sub_82197948): scene 17's help line text, its scroll
// restarted.
void HelpLineSet(Guest& g, uint32_t string) {
  UiMovie* movie = Movie();
  g.Call(sub_8211C3C8, movie, 17, 0, string);  // UiMovie::SetText
  g.Call(sub_8211C740, movie, 17, 0, 1);       // UiMovie::SetTextScroll
  g.Call(sub_8211C7C8, movie, 17, 0);          // UiMovie::RestartTextScroll
}

// CarDealer::UpdatePage (sub_821829A0): the page shown run with the mode
// (Page0 to Page5: sub_8217EE80, sub_821812D8, sub_821814B0, sub_8217F900,
// sub_8217FA88, sub_8217FAD8). The original builds that table on its frame
// (+80); a page past it would call a word of the frame, so nothing runs.
void CarDealerUpdatePage(Guest& g, MessageDispatcher* mode) {
  static constexpr uint32_t kPages[6] = {0x8217EE80, 0x821812D8, 0x821814B0,
                                         0x8217F900, 0x8217FA88, 0x8217FAD8};
  guest::StackFrame frame(g.ctx, 112);
  u32_be* table = At<u32_be>(frame.Local(80));
  for (uint32_t i = 0; i < 6; i++) {
    table[i] = kPages[i];
  }
  switch (Pages()->page) {
    case -1: return;
    case 0: CarDealerPage0(g); return;
    case 1: CarDealerPage1(g, mode); return;
    case 2: CarDealerPage2(g, mode); return;
    case 3: CarDealerPage3(g, mode); return;
    case 4: CarDealerPage4(mode); return;
    case 5: CarDealerPage5(mode); return;
    default: return;
  }
}

// CarDealer::SetHeader (sub_82180AD8): the header's two texts (scene 2's
// nodes 1 and 2).
void CarDealerSetHeader(uint32_t first, uint32_t second) {
  UiMovie* movie = Movie();
  MovieNode* one = UiMovieFindNode(movie, 2, 1);
  MovieNode* two = UiMovieFindNode(movie, 2, 2);
  At<MovieTextNode>(guest::AddressOf(one))->text_id = first;
  At<MovieTextNode>(guest::AddressOf(two))->text_id = second;
}

// CarDealer::ShowBusy (sub_8217F448): the busy sign shown, then its loop
// (UiMovie::LoopLast, sub_8211DFA8).
void CarDealerShowBusy(Guest& g) {
  UiMovie* movie = Movie();
  Play(g, movie, kBusyShow);
  Play(g, movie, kBusyLoop);
  g.Call(sub_8211DFA8, movie);
}

// CarDealer::HideBusy (sub_8217F4C8) and HideBusyNow (sub_8217F530): the sign
// hidden, its loop stopped (and the hiding finished at once).
void CarDealerHideBusy(Guest& g, bool now) {
  UiMovie* movie = Movie();
  Play(g, movie, kBusyHide);
  if (now) {
    UiMovieFinishNamed(g, movie, kBusyHide);
  }
  UiMovieFinishNamed(g, movie, kBusyLoop);
}

// CarDealer::ReloadStandModel (sub_8217F220): the stand's model reloaded for
// the car shown (GarageStage::ReloadModel, sub_8217D768, with its block,
// CarModels::BlockOf, sub_82158AD0); its answer kept.
void CarDealerReloadStandModel(Guest& g) {
  const CarDealerList* dealer = Dealer();
  const uint32_t entry = *guest::Element<u32_be>(dealer->entries, uint32_t(dealer->first + dealer->offset));
  const uint32_t block = g.Call(sub_82158AD0, uint32_t(At<CarDealerEntry>(entry)->car_id));
  const uint32_t holder = At<u32_be>(*At<u32_be>(kStandScreens))[0];
  const uint32_t loaded = g.Call(sub_8217D768, holder, block);
  Dealer()->stand_loaded = loaded;
  Dealer()->color_row = 0;
  Dealer()->color_first_row = 0;
}

// CarDealer::OpenMovie (sub_8217EAF8): state 1, UiMovies::Open (sub_8211E9C8)
// of movie 4; its answer.
uint32_t CarDealerOpenMovie(Guest& g) { return g.Call(sub_8211E9C8, kDealerMovie, kDealerMovieAsset); }

// CarDealer::OnMessage40 (sub_8217EB08), CloseDetail (sub_8217EB20) and OnNo
// (sub_8217EBC0): the dialogs' replies.
void CarDealerOnMessage40() { Dealer()->dialog = 1; }
void CarDealerCloseDetail() { Dealer()->detail_open = 0; }
void CarDealerOnNo() { Dealer()->answered_yes = 0; }

// CarDealer::AfterDetail (sub_8217EB38): once the spec sheet is closed, back
// to the car's page (+44 set) or leaving.
void CarDealerAfterDetail() {
  CarDealerList* dealer = Dealer();
  if (dealer->detail_open != 0) {
    return;
  }
  if (dealer->unknown_44 != 0) {
    StartTransition(Pages(), kLeaveStep, kCarStep, kCarPage);
  } else {
    StartTransition(Pages(), kCloseStep, -1, -1);
  }
}

// CarDealer::OnMessage26 (sub_82180F28): straight to the car's page, then
// its prompts (CarDealer::SetPrompts); SetPrompts' answer.
uint32_t CarDealerOnMessage26() {
  ScreenPages* pages = Pages();
  if (pages->page != kCarPage) {
    pages->unknown_8 = pages->page;
  }
  pages->pending = -1;
  pages->page = kCarPage;
  pages->pending_after = -1;
  return CarDealerSetPrompts({0, 1, -1}, {0, 1, -1});
}

// CarDealer::Page4 (sub_8217FA88) and Page5 (sub_8217FAD8): leaving (the
// mode unloads the screen) and done.
void CarDealerPage4(MessageDispatcher* mode) { QueueMessage(mode, kUnloadMessage); }
void CarDealerPage5(MessageDispatcher* mode) { QueueMessage(mode, kDoneMessage); }

// ---- The pages, the status and the spec sheet.

namespace {

// MenuList's calls: Update, Accepted, Cancelled.
MenuList* DealerMenu() { return At<MenuList>(*At<u32_be>(kDealerMenu)); }
void UpdateMenu(Guest& g) { game::MenuListUpdate(g, DealerMenu()); }
bool Accepted(Guest& g, MenuList* menu) { return game::MenuListAccepted(g, menu); }
bool Cancelled(Guest& g, MenuList* menu) { return game::MenuListCancelled(g, menu); }

// The menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;
constexpr uint32_t kSoundRefuse = 3;
constexpr uint32_t kSoundMove = 4;

// Messages to the mode.
constexpr uint32_t kColorPickedMessage = 28;
constexpr uint32_t kFirstCarMessage = 34;

// SetUpSpecSheet's engine word by the spec's engine type (0 to 7; others
// leave it).
constexpr uint32_t kSpecSheetEngines[8] = {6, 2, 3, 4, 6, 0, 1, 5};

}  // namespace

// CarDealer::Page0 (sub_8217EE80): the kind menu (the two lists): moving
// runs transition 2, picking a list with cars transitions 4 and 6 to page 1,
// cancelling transition 3 to page 4.
void CarDealerPage0(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's (MenuSound::Play's records sit below it).
  UpdateMenu(g);
  if (DealerMenu()->unknown_24[0] != 0) {
    StartTransition(Pages(), 2, kNoPage, 0);
    PlayMenuSound(g, kSoundMove);
    return;
  }
  if (Accepted(g, DealerMenu())) {
    const uint32_t kind = DealerMenu()->selection;
    if (kind == 0) {
      Dealer()->entries = AddressOf(Dealer()->lists[0].entries);
    } else if (kind == 1) {
      Dealer()->entries = AddressOf(Dealer()->lists[1].entries);
    }
    Dealer()->unknown_44 = kind;
    if (At<CarEntryList>(Dealer()->entries)->count != 0) {
      StartTransition(Pages(), 4, 6, 1);
      PlayMenuSound(g, kSoundAccept);
    } else {
      PlayMenuSound(g, kSoundRefuse);
    }
    return;
  }
  if (Cancelled(g, DealerMenu())) {
    StartTransition(Pages(), 3, kNoPage, 4);
    PlayMenuSound(g, kSoundCancel);
  }
}

// CarDealer::Page1 (sub_821812D8): the car list: moving runs transition 7,
// picking a car transitions 9 and 11 to page 2; cancelling goes back to
// the kinds (transition 8), or with an empty garage asks for a first car
// (message 34, no page).
void CarDealerPage1(Guest& g, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 112);  // The original's (MenuSound::Play's records sit below it).
  UpdateMenu(g);
  MenuList* menu = DealerMenu();
  if (MenuListMoved(menu)) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(), 7, kNoPage, 1);
    return;
  }
  if (Accepted(g, menu)) {
    Dealer()->first = int32_t(DealerMenu()->selection);
    Dealer()->offset = int32_t(DealerMenu()->unknown_4[0]);
    StartTransition(Pages(), 9, 11, 2);
    PlayMenuSound(g, kSoundAccept);
    return;
  }
  if (!Cancelled(g, DealerMenu())) {
    return;
  }
  PlayMenuSound(g, kSoundCancel);
  if (Dealer()->garage_empty == 0) {
    StartTransition(Pages(), 8, kNoPage, 0);
    return;
  }
  CarDealerShowFirstCarDialog(g);
  Dealer()->dialog = 0;
  QueueMessage(mode, kFirstCarMessage);
  HidePage(Pages());
}

// CarDealer::Page3 (sub_8217F900): the colors: moving runs transition 17;
// picking one checks the plate's limits, keeps the color and its first row
// shown, runs transition 19 with no page and posts message 28; cancelling
// goes back to the car (transition 18).
void CarDealerPage3(Guest& g, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 112);  // The original's (MenuSound::Play's records sit below it).
  UpdateMenu(g);
  MenuList* menu = DealerMenu();
  if (MenuListMoved(menu)) {
    StartTransition(Pages(), 17, kNoPage, 3);
    PlayMenuSound(g, kSoundMove);
    return;
  }
  if (Accepted(g, menu)) {
    CarDealerCheckLimits();
    Dealer()->color_row = DealerMenu()->selection;
    Dealer()->color_first_row = DealerMenu()->unknown_4[0];
    StartTransition(Pages(), 19, kNoPage, kNoPage);
    QueueMessage(mode, kColorPickedMessage);
    PlayMenuSound(g, kSoundAccept);
    return;
  }
  if (Cancelled(g, DealerMenu())) {
    StartTransition(Pages(), 18, kNoPage, 2);
    PlayMenuSound(g, kSoundCancel);
  }
}

// CarDealer::FillStatus (sub_82181978): the movie's pose reset, then scene
// 15's status: the player's name (unless the garage is empty), money, day
// and weekday; the prompts; the data's flags reset.
void CarDealerFillStatus(Guest& g) {
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  if (Dealer()->garage_empty == 0) {
    g.Call(sub_8211DAF0, movie, 15, 6, Dealer()->player_name);  // UiMovie::SetChildNameText
  }
  g.Call(sub_8211C908, movie, 15, 9, uint32_t(Dealer()->money));    // UiMovie::SetNumberText
  g.Call(sub_8211C3C8, movie, 15, 13, 8, uint32_t(Dealer()->day));  // UiMovie::SetText
  MovieTextNode* weekday = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 15, 11));
  weekday->text_id = uint32_t(Dealer()->weekday);
  CarDealerSetPrompts({0, 1, -1}, {0, 1, -1});
  Dealer()->unknown_8 = 0;
  Dealer()->stand_shown = 0;
  Dealer()->unknown_0 = 1;
  Dealer()->stand_loaded = 0;
}

// CarDealer::SetUpSpecSheet (sub_8217EFD0): the spec sheet's data filled
// from the car shown, and its CarData made from a car with the model's
// stock settings (Car::Clear sub_820CD590, Car::SetModel sub_820CD648,
// CarData::FromGarageCar sub_82177AB0) built in the original's frame.
void CarDealerSetUpSpecSheet(Guest& g) {
  guest::StackFrame frame(g.ctx, 1984);
  const uint32_t entry = ShownEntry(Dealer());
  SpecSheetData* sheet = At<SpecSheetData>(*At<u32_be>(kSpecSheetData));
  const SpecBlock2& spec = EntrySpec(entry)->block2;
  sheet->opened_by = 1;
  sheet->figures[0] = 0;
  sheet->figures[1] = int32_t(uint32_t(spec.words_72[0]));
  sheet->figures[2] = int32_t(uint32_t(spec.words_72[1]));
  sheet->figures[3] = int32_t(uint32_t(spec.words_72[3]));
  sheet->figures[4] = int32_t(uint32_t(spec.words_72[2]));
  sheet->car = At<CarDealerEntry>(entry)->car_id;
  sheet->maker = spec.unknown_129;
  sheet->layout = spec.unknown_130;
  if (spec.engine_type < 8) {
    sheet->engine_icon = kSpecSheetEngines[spec.engine_type];
  }
  sheet->turbo = spec.turbo != 0 ? 1 : 0;
  sheet->displacement = spec.displacement;
  sheet->most_power = TruncateToInt32(double(float(spec.unknown_12)));
  sheet->most_power_rpm = TruncateToInt32(double(float(spec.unknown_16)));
  sheet->peak_torque = float(spec.unknown_20);
  sheet->peak_rpm = TruncateToInt32(double(float(spec.unknown_24)));
  Car* car = At<Car>(frame.Local(80));
  race_setup::ClearCar(g, car);
  race_setup::SetModel(g, car, At<CarDealerEntry>(entry)->car_id);
  const uint32_t stage = At<u32_be>(*At<u32_be>(kStandScreens))[0];
  g.Call(sub_82177AB0, stage, car, AddressOf(sheet->car_data));  // CarData::FromGarageCar
}

namespace {
constexpr uint32_t kMessageMovie = 19;  // The message box's movie.
constexpr uint32_t kSpecSheetMessage = 24;
constexpr uint32_t kRefusedMessage = 37;
// Car ids 2 and 43 are one car's two versions (button 166 swaps them).
constexpr uint32_t kTwinCars[2] = {2, 43};
}  // namespace

// CarDealer::Page2 (sub_821814B0): the car's page, with the action menu
// and the colors' menu: moving either runs transition 12 or 13; the first
// action (buy) refuses with a full garage (string 22) or too little money
// (string 23) in the message box, else goes to the colors (transitions 15
// and 16, the first list) or straight to the plate (transition 21, message
// 28); the second opens the spec sheet (message 24). Cancelling runs
// transition 14 back to the list; button 166 swaps the twin cars.
void CarDealerPage2(Guest& g, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 144);  // The original's (MenuSound::Play's records sit below it).
  UpdateMenu(g);
  game::MenuListUpdate(g, At<MenuList>(*At<u32_be>(kDealerMenu2)));
  if (MenuListMoved(DealerMenu())) {
    StartTransition(Pages(), 12, kNoPage, 2);
    PlayMenuSound(g, kSoundMove);
    return;
  }
  if (MenuListMoved(At<MenuList>(*At<u32_be>(kDealerMenu2)))) {
    StartTransition(Pages(), 13, kNoPage, 2);
    PlayMenuSound(g, kSoundMove);
    return;
  }
  if (Accepted(g, DealerMenu())) {
    const int32_t price = int32_t(EntrySpec(ShownEntry(Dealer()))->block2.words_72[kPriceWord]);
    UiMovie* message = FindMovie(kMessageMovie);
    PlayMenuSound(g, kSoundAccept);
    const uint32_t action = DealerMenu()->selection;
    if (action == 1) {
      CarDealerSetUpSpecSheet(g);
      QueueMessage(mode, kSpecSheetMessage);
      HidePage(Pages());
      CarDealerSetPrompts({0, -1, -1}, {1, -1, -1});
      return;
    }
    if (action != 0) {
      return;
    }
    uint32_t refusal = 0;
    if (int32_t(Dealer()->garage_slots) <= Dealer()->garage_count) {
      refusal = 22;
    } else if (price > Dealer()->money) {
      refusal = 23;
    } else if (Dealer()->unknown_44 == 0) {
      StartTransition(Pages(), 15, 16, 3);
      return;
    } else {
      CarDealerCheckLimits();
      QueueMessage(mode, kColorPickedMessage);
      StartTransition(Pages(), 21, kNoPage, kNoPage);
      return;
    }
    QueueMessage(mode, kRefusedMessage);
    HidePage(Pages());
    CarDealerSetPrompts({0, -1, -1}, {0, -1, -1});
    g.Call(sub_8211C3C8, message, -1, 0, refusal);  // UiMovie::SetText
    return;
  }
  if (Cancelled(g, DealerMenu())) {
    StartTransition(Pages(), 14, kNoPage, 1);
    Dealer()->stand_shown = 0;
    PlayMenuSound(g, kSoundCancel);
    return;
  }
  if (!game::MenuListPressed166(g, DealerMenu())) {
    return;
  }
  CarDealerEntry* entry = At<CarDealerEntry>(ShownEntry(Dealer()));
  if (int32_t(entry->car_id) == int32_t(kTwinCars[1])) {
    entry->car_id = kTwinCars[0];
    CarDealerReloadStandModel(g);
    HelpLineSet(g, 1865);
  } else if (int32_t(entry->car_id) == int32_t(kTwinCars[0])) {
    entry->car_id = kTwinCars[1];
    CarDealerReloadStandModel(g);
    HelpLineSet(g, 1906);
  }
}

// ---- Buying, the dialogs' answers and the menus' openers.

namespace {

constexpr uint32_t kBoughtMessage = 32;
constexpr int16_t kMostBought = 9999;  // The stats' bought-cars count stops here.
constexpr int32_t kColorsShown = 9;
constexpr int32_t kCarRowsShown = 4;
// .rdata: the value bump for two-shade paints and for the others, 1/255
// and 255.
constexpr uint32_t kTwoShadeValueBump = 0x82002FD4;
constexpr uint32_t kValueBump = 0x82002FD8;
constexpr uint32_t kByteToUnit = 0x820021C0;
constexpr uint32_t kUnitToByte = 0x82000C54;

// MenuList::Init (sub_82209868) with its six action words, the last two on
// a frame of the caller's size.
void InitMenu(Guest& g, uint32_t frame_bytes, uint32_t menu, uint32_t count, uint32_t shown,
              uint32_t down, uint32_t up, uint32_t left, uint32_t right) {
  guest::StackFrame frame(g.ctx, frame_bytes);
  *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
  *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
  g.Call(sub_82209868, menu, count, shown, 1, down, up, left, right);
}
void InitDealerMenu(Guest& g, uint32_t frame_bytes, uint32_t menu, uint32_t count, uint32_t shown) {
  InitMenu(g, frame_bytes, menu, count, shown, kMenuDown, kMenuUp, kMenuLeft, kMenuRight);
}

// MenuList::SetSelection (sub_822099C8), in line.
void SetSelection(MenuList* menu, uint32_t selection) {
  const uint32_t old = menu->selection;
  menu->selection = selection;
  menu->previous_selection = old;
}

void FitMenu(Guest& g, MenuList* menu) { game::MenuListFit(menu, true); }

// A swatch record (VirtualAlloc'd) for the paint: its HSV (saturation and
// value 0 to 1, the value raised by the paint kind's bump) and the RGB
// sub_8226F9D8 makes from it into the frame's +128. The frame's +96 to +127
// hold the integer conversions as the original leaves them.
uint32_t MakeSwatch(Guest& g, const Paint& paint, const guest::StackFrame& frame) {
  const uint32_t record = AllocPages(g, sizeof(SwatchRecord));
  SwatchRecord* swatch = At<SwatchRecord>(record);
  const float to_unit = *At<guest::f32_be>(kByteToUnit);
  u32_be* doubles = At<u32_be>(frame.Local(96));
  const uint32_t hue = paint.hue;
  doubles[0] = 0;
  doubles[1] = hue;
  swatch->hue = float(hue);
  const uint32_t saturation = paint.saturation;
  doubles[2] = 0;
  doubles[3] = saturation;
  swatch->saturation = float(saturation) * to_unit;
  const bool two_shade = paint.type == 1;
  const int32_t bump = int32_t(*At<u32_be>(two_shade ? kTwoShadeValueBump : kValueBump));
  const int32_t raised = int32_t(uint32_t(paint.unknown_7) + uint32_t(bump));
  const int32_t value = raised < 0 ? 0 : (raised > 255 ? 255 : raised);
  u32_be* value_double = doubles + (two_shade ? 4 : 6);
  value_double[0] = 0;
  value_double[1] = uint32_t(value);
  swatch->value = float(value) * to_unit;
  g.Call(sub_8226F9D8, frame.Local(128), AddressOf(&swatch->hue));  // HSV to RGB
  const guest::f32_be* rgb = At<guest::f32_be>(frame.Local(128));
  const float to_byte = *At<guest::f32_be>(kUnitToByte);
  swatch->red = TruncateToInt32(double(float(rgb[0]) * to_byte));
  swatch->green = TruncateToInt32(double(float(rgb[1]) * to_byte));
  swatch->blue = TruncateToInt32(double(float(rgb[2]) * to_byte));
  return record;
}

}  // namespace

// CarDealer::Buy (sub_82180D18): the price paid (money never below 0); a
// garage car made for the car (GarageCar::Reset sub_82110370, SetCar
// sub_82110400) in the color picked and added to the save
// (sub_82116E48); the bought count raised; the plate the editor made given
// to the new car (the garage's last). The first car becomes the selected
// one and starts the career (sub_82115E40); with +24 set the name is taken
// (sub_82115B30) and shown again. The garage car is built in the
// original's frame (+96).
void CarDealerBuy(Guest& g) {
  guest::StackFrame frame(g.ctx, 2112);
  const PlateEditorData* plate = At<PlateEditorData>(*At<u32_be>(kPlateEditorData));
  SaveData* save = SaveDataOf(0);
  const uint32_t price = EntrySpec(ShownEntry(Dealer()))->block2.words_72[kPriceWord];
  const int32_t left = int32_t(uint32_t(save->unknown_6116) - price);
  save->unknown_6116 = uint32_t(left >= 0 ? left : 0);
  const uint32_t car_id = At<CarDealerEntry>(ShownEntry(Dealer()))->car_id;
  SavedCar* bought = At<SavedCar>(frame.Local(96));
  Car* car = At<Car>(AddressOf(bought->car));
  g.Call(sub_82110370, bought);          // GarageCar::Reset
  CarSetModelAndClass(g, bought, car_id);  // GarageCar::SetCar
  const uint16_t color = uint16_t(Dealer()->color_first_row + Dealer()->color_row);
  if (uint16_t(car->unknown_4) == 0xFFFF) {
    car->unknown_4 = int16_t(color);
  }
  const uint16_t previous = car->unknown_0;
  car->unknown_0 = color;
  car->unknown_2 = previous;
  g.Call(sub_82116E48, save, bought);  // SaveData::AddGarageCar
  if (save->stats.unknown_6004 < kMostBought) {
    save->stats.unknown_6004 = int16_t(save->stats.unknown_6004 + 1);
  }
  SaveGarage& garage = save->garage;
  const int32_t last = int32_t(garage.list.count) - 1;
  SavedCar& saved = garage.CarAt(uint32_t(last));
  // The plate and the confirmation's word after it.
  std::memcpy(&At<Car>(AddressOf(saved.car))->options,
              reinterpret_cast<const uint8_t*>(plate) + offsetof(PlateEditorData, plate), sizeof(CarOptions));
  if (Dealer()->garage_empty != 0) {
    garage.selected = uint32_t(last);
  } else if (Dealer()->unknown_24 != 0) {
    UiMovie* movie = Movie();
    garage.selected = uint32_t(last);
    CareerPickNext(g, save, true);
    const u32_be* name = reinterpret_cast<const u32_be*>(&save->unknown_8);
    for (int i = 0; i < 5; i++) {
      Dealer()->player_name[i] = name[i];
    }
    g.Call(sub_8211DAF0, movie, 15, 6, Dealer()->player_name);  // UiMovie::SetChildNameText
  }
  if (Dealer()->garage_empty != 0) {
    g.Call(sub_82115E40, save);
  }
}

// CarDealer::OnDialogDone (sub_82181010): the answer to the dialog asked.
// 0, the first car: yes leaves (transition 3 to page 5), no back to the
// list. 1: back to the list (transition 14). 2, buying: no back to the car
// (message 32, transitions 10 and 11); yes buys the first car at once,
// else asks whether to drive the new car (dialog 3). 3: buys, keeping the
// answer. The original's frame is kept (Buy's garage car sits below it).
void CarDealerOnDialogDone(Guest& g, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 112);
  CarDealerList* dealer = Dealer();
  const uint32_t dialog = dealer->dialog;
  bool buy = false;
  if (dialog == 0) {
    if (dealer->answered_yes != 0) {
      StartTransition(Pages(), 3, kNoPage, 5);
      Dealer()->unknown_8 = 1;
    } else {
      ShowPage(Pages(), 1);
    }
  } else if (dialog == 1) {
    StartTransition(Pages(), 14, kNoPage, 1);
    CarDealerSetPrompts({0, 1, -1}, {0, 1, -1});
    Dealer()->stand_shown = 0;
  } else if (dialog == 2) {
    if (dealer->answered_yes == 0) {
      QueueMessage(mode, kBoughtMessage);
      StartTransition(Pages(), 10, 11, 2);
    } else if (dealer->garage_empty != 0) {
      buy = true;
    } else {
      CarDealerShowDriveDialog(g);
      QueueMessage(mode, kFirstCarMessage);
      Dealer()->dialog = 3;
    }
  } else if (dialog == 3) {
    dealer->unknown_24 = dealer->answered_yes != 0 ? 1 : 0;
    buy = true;
  }
  if (buy) {
    StartTransition(Pages(), 3, kNoPage, 4);
    QueueMessage(mode, kBoughtMessage);
    CarDealerBuy(g);
  }
}

// CarDealer::OpenListMenu (sub_821821E8): the kind menu (two entries) on
// +40's kind, its bar, texts and highlights, and the help line (string 551
// + the kind, 584 for an empty list).
void CarDealerOpenListMenu(Guest& g) {
  UiMovie* movie = Movie();
  InitDealerMenu(g, 160, *At<u32_be>(kDealerMenu), 2, 2);
  SetSelection(DealerMenu(), Dealer()->unknown_40);
  CarDealerSetKindBar(int32_t(uint32_t(Dealer()->unknown_40) * 40));
  for (uint32_t child = 5; child < 7; child++) {
    g.Call(sub_8211C3C8, movie, 8, child, uint64_t(child) + 119);  // UiMovie::SetText
  }
  MovieTextNode* second = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 11, 1));
  MovieTextNode* first = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 11, 0));
  const uint32_t kind = DealerMenu()->selection;
  if (kind < 2) {
    second->text_id = kind;
    first->text_id = kind;
  }
  uint32_t help = kind + 551;
  if (kind < 2 && Dealer()->lists[kind].count == 0) {
    help = 584;
  }
  HelpLineSet(g, help);
}

// ---- The car cards (CarCard, CarCards) and the spec sheet (CarDetail, movie 18)

namespace {

constexpr uint32_t kCarDetailMovie = 18;
// The cards' strings: a name from the spec (string 1935 on, by the spec's
// block-2 byte 129), the car's two names (1647 and 1719 on, by its id), the
// card's label (436), the sheet's title (20) and price label (528), and the
// dialog's two answers (2 and 3).
constexpr uint32_t kSpecByteStrings = 1935;
constexpr uint32_t kCarNameStrings = 1647;
constexpr uint32_t kCarSecondNameStrings = 1719;
constexpr uint32_t kCardLabelString = 436;
constexpr uint32_t kDetailTitleString = 20;
constexpr uint32_t kDetailPriceString = 528;
constexpr uint32_t kFirstAnswerString = 2;
constexpr uint32_t kSecondAnswerString = 3;
// The cards shown at once (scene 7's children 5 to 8).
constexpr int32_t kCardsShown = 4;
constexpr int32_t kFirstCard = 5;
// CarDetail::Open's message to the screen.
constexpr uint32_t kMessageDetailOpened = 36;

// UiMovie::SetNodeText (sub_8211C9B0) of a string without arguments, and
// UiMovie::SetNodeNumberText (sub_8211CBE0).
void SetCardText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  g.Call(sub_8211C9B0, movie, node, string);
}
void SetCardNumber(Guest& g, UiMovie* movie, MovieNode* node, uint32_t value) {
  g.Call(sub_8211CBE0, movie, node, value);
}

// CarCard::Fill (sub_821800B8): a card (a group of the dealer's movie) from a
// list entry: its picture, the spec's name, the car's names, its price and
// the label.
void FillCarCard(Guest& g, MovieGroup* card, const CarDealerEntry* entry) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: SetNodeText spills into it.
  UiMovie* movie = Movie();
  const CarSpec* spec = EntrySpec(AddressOf(entry));
  const int32_t car_id = int32_t(entry->car_id);
  reinterpret_cast<MoviePicture*>(Child(card, 3))->texture_entry = uint32_t(CarPicture(car_id));
  SetCardText(g, movie, Child(card, 5), spec->block2.unknown_129 + kSpecByteStrings);
  SetCardText(g, movie, Child(card, 6), uint32_t(entry->car_id) + kCarNameStrings);
  SetCardText(g, movie, Child(card, 7), uint32_t(entry->car_id) + kCarSecondNameStrings);
  SetCardNumber(g, movie, Child(card, 8), spec->block2.value);
  SetCardText(g, movie, Child(card, 9), kCardLabelString);
}

// CarCards::FillAll (sub_821801E8): the cards shown (scene 7's 5 to 8) from
// the list's rows from the first shown, as many as there are entries.
void FillCarCards(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, under which the cards' frames sit.
  UiMovie* movie = Movie();
  const int32_t count = int32_t(At<CarEntryList>(Dealer()->entries)->count);
  for (int32_t row = 0; row < kCardsShown; row++) {
    if (row >= count) {
      continue;
    }
    const uint32_t first = DealerMenu()->unknown_4[0];
    MovieGroup* card = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 7, kFirstCard + row));
    const uint32_t entry = *guest::Element<u32_be>(Dealer()->entries, first + uint32_t(row));
    FillCarCard(g, card, At<CarDealerEntry>(entry));
  }
}

// CarCard::FillDetail (sub_82180690): the spec sheet (movie 18) for the car
// shown: its dialog's button reset, the names, the price and the labels.
void FillCarDetail(Guest& g) {
  guest::StackFrame frame(g.ctx, 192);  // The original's: SetNodeText spills into it.
  UiMovie* movie = FindMovie(kCarDetailMovie);
  const uint32_t entry_address = ShownEntry(Dealer());
  const CarDealerEntry* entry = At<CarDealerEntry>(entry_address);
  const CarSpec* spec = EntrySpec(entry_address);
  movie->cursor = 0;
  SetCardText(g, movie, UiMovieFindNode(movie, -1, 4), kDetailTitleString);
  SetCardText(g, movie, UiMovieFindNode(movie, -1, 5), spec->block2.unknown_129 + kSpecByteStrings);
  SetCardText(g, movie, UiMovieFindNode(movie, -1, 6), uint32_t(entry->car_id) + kCarNameStrings);
  SetCardText(g, movie, UiMovieFindNode(movie, -1, 7),
              uint32_t(entry->car_id) + kCarSecondNameStrings);
  SetCardNumber(g, movie, UiMovieFindNode(movie, 1, 2), spec->block2.value);
  SetCardText(g, movie, UiMovieFindNode(movie, 1, 4), kDetailPriceString);
  SetCardText(g, movie, UiMovieFindNode(movie, 1, 3), kCardLabelString);
  SetCardText(g, movie, UiMovieFindNode(movie, 2, 3), kFirstAnswerString);
  SetCardText(g, movie, UiMovieFindNode(movie, 2, 4), kSecondAnswerString);
}

// CarDetail::Open (sub_82180F70, message 29): the sheet filled and marked
// open, the dialog asked 2, and message 36 queued to the screen.
void OpenCarDetail(Guest& g, MessageDispatcher* dispatcher) {
  Dealer()->detail_open = 1;
  FillCarDetail(g);
  Dealer()->dialog = 2;
  QueueMessage(dispatcher, kMessageDetailOpened);
}

}  // namespace

// CarDealer::OpenCarList (sub_82182338): both menus over the list (at most
// 4 rows shown), the cursor where it was; the rows shown, the arrows, the
// cards (FillCarCards) and the car's help line (string
// 1863 + its id).
void CarDealerOpenCarList(Guest& g) {
  UiMovie* movie = Movie();
  const uint32_t count = At<CarEntryList>(Dealer()->entries)->count;
  const uint32_t shown = int32_t(count) < kCarRowsShown ? count : uint32_t(kCarRowsShown);
  InitDealerMenu(g, 176, *At<u32_be>(kDealerMenu), count, shown);
  InitMenu(g, 176, *At<u32_be>(kDealerMenu2), count, shown, 162, 161, kMenuUp, kMenuDown);
  SetSelection(DealerMenu(), uint32_t(Dealer()->first));
  DealerMenu()->unknown_4[0] = uint32_t(Dealer()->offset);
  FitMenu(g, DealerMenu());
  for (int32_t row = 0; row < kCarRowsShown; row++) {
    UiMovieFindNode(movie, 7, row + 5)->visible = row < int32_t(count) ? 1 : 0;
  }
  MovieNode* arrows = UiMovieFindNode(movie, 7, 1);
  if (int32_t(count) > kCarRowsShown) {
    arrows->visible = 1;
    CarDealerSetScrollArrows(int32_t(DealerMenu()->unknown_4[0]), int32_t(count));
  } else {
    arrows->visible = 0;
  }
  FillCarCards(g);
  const uint32_t row = DealerMenu()->selection;
  const uint32_t entry = *guest::Element<u32_be>(Dealer()->entries, DealerMenu()->unknown_4[0] + row);
  HelpLineSet(g, At<CarDealerEntry>(entry)->car_id + 1863);
}

// CarDealer::OpenCar (sub_82182500): the action menu, the list's cursor
// kept in the second menu, the kind bar, scene 8's texts, the car's info,
// the arrows (hidden for a one-car list) and the stand (sub_82176E38).
void CarDealerOpenCar(Guest& g) {
  UiMovie* movie = Movie();
  InitDealerMenu(g, 144, *At<u32_be>(kDealerMenu), 2, 2);
  MenuList* list = At<MenuList>(*At<u32_be>(kDealerMenu2));
  SetSelection(list, uint32_t(Dealer()->first));
  At<MenuList>(*At<u32_be>(kDealerMenu2))->unknown_4[0] = uint32_t(Dealer()->offset);
  FitMenu(g, At<MenuList>(*At<u32_be>(kDealerMenu2)));
  CarDealerSetKindBar(int32_t(DealerMenu()->selection * 40));
  g.Call(sub_8211C3C8, movie, 8, 5, 127);  // UiMovie::SetText
  g.Call(sub_8211C3C8, movie, 8, 6, 112);
  CarDealerShowCarInfo(g, uint32_t(Dealer()->offset + Dealer()->first));
  const uint32_t shown = At<CarEntryList>(Dealer()->entries)->count == 1 ? 0 : 1;
  UiMovieFindNode(movie, -1, 23)->visible = shown;
  UiMovieFindNode(movie, -1, 24)->visible = shown;
  g.Call(sub_82176E38, At<u32_be>(*At<u32_be>(kStandScreens))[0], 0u);
}

// CarDealer::OpenColors (sub_82182650): the colors' menu over the car's
// paints (at most 9 shown) on the color kept, its bar and arrows; the swatch
// records made again; the swatches shown or hidden by count, colored; the
// stand's car in the color (GarageStage::ShowCarById, sub_82180B40); help
// string 553.
void CarDealerOpenColors(Guest& g) {
  guest::StackFrame frame(g.ctx, 240);
  UiMovie* movie = Movie();
  const CarSpec* spec = EntrySpec(ShownEntry(Dealer()));
  const int32_t count = int32_t(spec->paints.unknown_268);
  {
    *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
    *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
    const uint32_t shown = uint32_t(count > kColorsShown ? kColorsShown : count);
    g.Call(sub_82209868, *At<u32_be>(kDealerMenu), uint32_t(count), shown, 1, uint32_t(kMenuDown),
           uint32_t(kMenuUp), uint32_t(kMenuLeft), uint32_t(kMenuRight));  // MenuList::Init
  }
  SetSelection(DealerMenu(), Dealer()->color_row);
  DealerMenu()->unknown_4[0] = Dealer()->color_first_row;
  FitMenu(g, DealerMenu());
  CarDealerSetColorBar(int32_t((DealerMenu()->selection << 5) + 3));
  UiMovieFindNode(movie, -1, 25)->visible = count > kColorsShown ? 1 : 0;
  while (Dealer()->swatches.count != 0) {
    SwatchList& list = Dealer()->swatches;
    list.count = list.count - 1;
    FreePages(g, list.colors[list.count]);
  }
  for (int32_t i = 0; i < count; i++) {
    const uint32_t record = MakeSwatch(g, *guest::Element<Paint>(AddressOf(spec->paints.paints), uint32_t(i)), frame);
    SwatchList& list = Dealer()->swatches;
    const uint32_t n = list.count;
    list.count = n + 1;
    *guest::Element<u32_be>(AddressOf(list.colors), n) = record;
  }
  const MovieGroup* swatches = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 26, 1));
  for (int32_t i = 0; i < swatches->child_count; i++) {
    UiMovieFindNode(movie, 26, swatches->first_child + i)->visible = i < count ? 1 : 0;
  }
  CarDealerShowSwatches(g);
  g.Call(sub_82180B40, Dealer()->color_first_row + Dealer()->color_row);  // GarageStage::ShowCarById
  HelpLineSet(g, 553);
}

// ---- Start and the transitions. Each transition takes its started word:
// the first call sets the movie's animations up and sets it; every call runs
// the movie (UiMovie::Run, sub_8211E378); the answer is whether it's done.

namespace {

// The fades' passes (.rdata).
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;

// Named animations: the kind and car menus' highlights (37 + the row), the
// action menu's (24 + the row), the colors' (134 + the row); the list's
// scroll steps.
constexpr int32_t kActionHighlight = 24;
constexpr int32_t kRowHighlight = 37;
constexpr int32_t kColorHighlight = 134;
constexpr int32_t kScrollUp = 47;
constexpr int32_t kScrollDown = 48;

void RunDealerMovie(Guest& g, UiMovie* movie) { g.Call(sub_8211E378, movie, 0u); }  // UiMovie::Run

// Plays a named animation and moves it to the looping list (LoopNamed,
// sub_8211DFA0).
void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  UiMoviePlayNamed(g, movie, named, 0, 0, 0, 0);
  UiMovieMoveNamedAnimation(movie, named, true);
}

uint32_t StandStage() { return At<u32_be>(*At<u32_be>(kStandScreens))[0]; }

// The list's scroll step played: down for +1, up for -1.
void PlayScrollStep(Guest& g, UiMovie* movie) {
  UiMovieFinishNamed(g, movie, kScrollUp);
  UiMovieFinishNamed(g, movie, kScrollDown);
  const int32_t step = int32_t(DealerMenu()->unknown_24[0]);
  if (step == 1) {
    UiMoviePlayNamed(g, movie, kScrollDown, 0, 0, 0, 0);
  } else if (step == -1) {
    UiMoviePlayNamed(g, movie, kScrollUp, 0, 0, 0, 0);
  }
}

}  // namespace

// CarDealer::Start (sub_82182A30): the lists built, the status filled, the
// kind menu opened (transitions 0 and 1 to page 0; 5 and 6 to page 1 for a
// first car); the stand drawn (GarageStage::SetDrawWord sub_82176B90 and
// Step sub_8217DD48, wrapped by subtick) and the screen faded in.
void CarDealerStart(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  CarDealerBuildLists(g);
  CarDealerFillStatus(g);
  if (Dealer()->garage_empty != 0) {
    StartTransition(Pages(), 5, 6, 1);
  } else {
    StartTransition(Pages(), 0, 1, 0);
  }
  g.Call(sub_82176B90, StandStage(), 0u);
  g.Call(sub_8217DD48, StandStage(), 0u, 1u);
  g.Call(sub_82176B90, StandStage(), 1u);
  ScreenFadesFadeIn(int32_t(*At<u32_be>(kFadeInPasses)), 0, 0, 0, 0);
}

// Transition1 (sub_8217FB28): the kind under the cursor highlighted if its
// list has cars; each kind's text grayed (color 2) when its list is empty.
bool CarDealerTransition1(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t kind = DealerMenu()->selection;
    if (kind < 2 && Dealer()->lists[kind].count != 0) {
      PlayLooped(g, movie, kRowHighlight + int32_t(kind));
    }
    SetNodeColor(g, movie, 8, 5, Dealer()->lists[0].count != 0 ? 0 : 2);
    SetNodeColor(g, movie, 8, 6, Dealer()->lists[1].count != 0 ? 0 : 2);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition3 (sub_8217FC58): fades out; done when the fades are.
bool CarDealerTransition3(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    ScreenFadesFadeOut(int32_t(*At<u32_be>(kFadeOutPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return FadesDone();
}

// Transition6 (sub_8217FD00): the action under the cursor and animation 34.
bool CarDealerTransition6(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, kActionHighlight + int32_t(DealerMenu()->selection));
    PlayLooped(g, movie, 34);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition11 (sub_8217FDC0): the row under the cursor and animations 86
// and 87; +28 set.
bool CarDealerTransition11(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, kRowHighlight + int32_t(DealerMenu()->selection));
    PlayLooped(g, movie, 86);
    PlayLooped(g, movie, 87);
    Dealer()->stand_shown = 1;
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition12 (sub_8217FEB0): the highlight moved from the previous row
// to the new one; the list's scroll step played (down for +1, up for -1).
bool CarDealerTransition12(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = int32_t(DealerMenu()->selection);
    UiMovieFinishNamed(g, movie, kRowHighlight + int32_t(DealerMenu()->previous_selection));
    PlayLooped(g, movie, kRowHighlight + row);
    PlayScrollStep(g, movie);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition16 (sub_8217FFB0): the color under the cursor highlighted.
bool CarDealerTransition16(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, kColorHighlight + int32_t(DealerMenu()->selection));
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition13 (sub_82181E18): the car list's cursor kept from the second
// menu, the stand's model reloaded, the car's info and help line.
bool CarDealerTransition13(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    MenuList* list = At<MenuList>(*At<u32_be>(kDealerMenu2));
    const uint32_t row = list->selection;
    const uint32_t first = list->unknown_4[0];
    Dealer()->first = int32_t(row);
    Dealer()->offset = int32_t(first);
    CarDealerReloadStandModel(g);
    const uint32_t index = first + row;
    CarDealerShowCarInfo(g, index);
    const uint32_t entry = *guest::Element<u32_be>(Dealer()->entries, index);
    HelpLineSet(g, At<CarDealerEntry>(entry)->car_id + 1863);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

namespace {
// UiMovie::Run's answer: 0 once the animation playing has ended.
bool MovieDone(Guest& g, UiMovie* movie) { return g.Call(sub_8211E378, movie, 0u) == 0; }
}  // namespace

// Transition19 (sub_82182060): the color's highlight finished, header
// texts 2 and 3, animation 156; done when the movie is.
bool CarDealerTransition19(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kColorHighlight + int32_t(DealerMenu()->selection));
    CarDealerSetHeader(2, 3);
    UiMoviePlayNamed(g, movie, 156, 0, 0, 0, 0);
    *started = 1;
  }
  return MovieDone(g, movie);
}

// Transition21 (sub_82182118): the row's highlight and animations 86 and
// 87 finished, header texts 1 and 3, animation 160.
bool CarDealerTransition21(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kRowHighlight + int32_t(DealerMenu()->selection));
    UiMovieFinishNamed(g, movie, 86);
    UiMovieFinishNamed(g, movie, 87);
    CarDealerSetHeader(1, 3);
    UiMoviePlayNamed(g, movie, 160, 0, 0, 0, 0);
    *started = 1;
  }
  return MovieDone(g, movie);
}

// Transition10 (sub_82183028): animation 158, the car's page opened, the
// stand's model reloaded, header texts 3 and 1.
bool CarDealerTransition10(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMoviePlayNamed(g, movie, 158, 0, 0, 0, 0);
    CarDealerOpenCar(g);
    CarDealerReloadStandModel(g);
    CarDealerSetHeader(3, 1);
    *started = 1;
  }
  return MovieDone(g, movie);
}

// Transition9 (sub_82182F68): the action's highlight and animation 34
// finished, animation 151, the stand's model reloaded, the car's page.
bool CarDealerTransition9(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kActionHighlight + int32_t(DealerMenu()->selection));
    UiMovieFinishNamed(g, movie, 34);
    UiMoviePlayNamed(g, movie, 151, 0, 0, 0, 0);
    CarDealerReloadStandModel(g);
    CarDealerOpenCar(g);
    *started = 1;
  }
  return MovieDone(g, movie);
}

// Transition4 (sub_82182C50): the car list opened from its top, header
// texts 0 and 1, the kind's highlight finished, animation 150.
bool CarDealerTransition4(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t kind = int32_t(DealerMenu()->selection);
    Dealer()->first = 0;
    Dealer()->offset = 0;
    CarDealerOpenCarList(g);
    CarDealerSetHeader(0, 1);
    UiMovieFinishNamed(g, movie, kRowHighlight + kind);
    UiMoviePlayNamed(g, movie, 150, 0, 0, 0, 0);
    *started = 1;
  }
  return MovieDone(g, movie);
}

namespace {

// The list's looping animations, once the list has come in.
constexpr int32_t kListLoopA = 75;
constexpr int32_t kListLoopB = 77;
// The kind's change animation and help lines (551 + the kind; 584 for an
// empty list).
constexpr int32_t kKindChange = 78;
constexpr uint32_t kKindHelp = 551;
constexpr uint32_t kEmptyKindHelp = 584;
// The car cards' scroll animations (FillCarCard fills the
// spare card at scene 7's child 9).
constexpr int32_t kCardsScrollA = 29;
constexpr int32_t kCardsScrollB = 30;
// The colors' scroll steps and the swatches' scroll animations.
constexpr int32_t kColorScrollUp = 143;
constexpr int32_t kColorScrollDown = 144;
constexpr int32_t kSwatchesScrollA = 145;
constexpr int32_t kSwatchesScrollB = 146;
// Car names' help lines: 1863 + the car id.
constexpr uint32_t kCarHelp = 1863;

void PlayListLoops(Guest& g, UiMovie* movie) {
  UiMoviePlayNamed(g, movie, kListLoopA, 0, 0, 0, 0);
  UiMovieMoveNamedAnimation(movie, kListLoopA, true);
  UiMoviePlayNamed(g, movie, kListLoopB, 0, 0, 0, 0);
  UiMovieMoveNamedAnimation(movie, kListLoopB, true);
}

// Goes to `next` through `step` (nothing queued after) and clears the
// started word.
void LeaveFor(int32_t next, int32_t step) {
  StartTransition(Pages(), step, -1, next);
  Pages()->unknown_24 = 0;
}

uint32_t EntryCarId(uint32_t index) {
  return At<CarDealerEntry>(*guest::Element<u32_be>(Dealer()->entries, index))->car_id;
}

}  // namespace

// Transition0 (sub_82182B20): the kind menu opened on its first row, header
// texts 0 and 0, animations 149 and 83 (83 looped); once the movie is done,
// the list's loops.
bool CarDealerTransition0(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Dealer()->unknown_40 = 0;
    CarDealerOpenListMenu(g);
    CarDealerSetHeader(0, 0);
    UiMoviePlayNamed(g, movie, 149, 1, 0, 0, 0);
    UiMoviePlayNamed(g, movie, 83, 1, 0, 0, 0);
    UiMovieMoveNamedAnimation(movie, 83, true);
    *started = 1;
  }
  const bool done = MovieDone(g, movie);
  if (done) {
    PlayListLoops(g, movie);
  }
  return done;
}

// Transition2 (sub_82181A88): the kind menu moved: scene 11's two pictures
// show the kind, the change animation replayed, the highlight moved (to a
// kind with cars), the scroll step played and the kind's help line.
bool CarDealerTransition2(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t kind = DealerMenu()->selection;
    const uint32_t previous = DealerMenu()->previous_selection;
    auto* picture_a = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 11, 1));
    auto* picture_b = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 11, 0));
    if (kind < 2) {
      picture_a->texture_entry = kind;
      picture_b->texture_entry = kind;
    }
    UiMovieFinishNamed(g, movie, kKindChange);
    UiMoviePlayNamed(g, movie, kKindChange, 1, 0, 0, 0);
    UiMovieFinishNamed(g, movie, kRowHighlight + int32_t(previous));
    if (kind < 2 && Dealer()->lists[kind].count != 0) {
      PlayLooped(g, movie, kRowHighlight + int32_t(kind));
    }
    PlayScrollStep(g, movie);
    const uint32_t now = DealerMenu()->selection;
    uint32_t help = now + kKindHelp;
    if (now < 2 && Dealer()->lists[now].count == 0) {
      help = kEmptyKindHelp;
    }
    HelpLineSet(g, help);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition5 (sub_82182D10): the first car's list (the first kind's) opened
// from its top, header texts 1 and 1, animations 159 and 83 (83 looped);
// once the movie is done, the list's loops.
bool CarDealerTransition5(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Dealer()->first = 0;
    Dealer()->offset = 0;
    CarDealerList* dealer = Dealer();
    dealer->entries = AddressOf(&dealer->lists[0]);
    Dealer()->unknown_44 = 0;
    CarDealerOpenCarList(g);
    CarDealerSetHeader(1, 1);
    UiMoviePlayNamed(g, movie, 159, 0, 0, 0, 0);
    UiMoviePlayNamed(g, movie, 83, 0, 0, 0, 0);
    UiMovieMoveNamedAnimation(movie, 83, true);
    *started = 1;
  }
  const bool done = MovieDone(g, movie);
  if (done) {
    PlayListLoops(g, movie);
  }
  return done;
}

// Transition7 (sub_82181C90): the action menu moved: the highlight moved;
// if the list scrolled, the cards refilled (FillCarCards),
// the spare card filled with the row scrolled in and the cards' scroll
// animation played, and the arrows set; the car's help line.
bool CarDealerTransition7(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t row = DealerMenu()->selection;
    const uint32_t previous = DealerMenu()->previous_selection;
    const MenuList* menu = DealerMenu();
    const uint32_t first = menu->unknown_4[0];
    const int32_t scrolled = int32_t(first - menu->unknown_4[1]);
    UiMovieFinishNamed(g, movie, kActionHighlight + int32_t(previous));
    PlayLooped(g, movie, kActionHighlight + int32_t(row));
    if (scrolled != 0) {
      const uint32_t count = At<CarEntryList>(Dealer()->entries)->count;
      MovieNode* spare = UiMovieFindNode(movie, 7, 9);
      FillCarCards(g);
      UiMovieFinishNamed(g, movie, kCardsScrollA);
      UiMovieFinishNamed(g, movie, kCardsScrollB);
      const uint32_t entries = Dealer()->entries;
      int32_t scroll = kCardsScrollA;
      if (scrolled < 0) {
        FillCarCard(g, reinterpret_cast<MovieGroup*>(spare),
                    At<CarDealerEntry>(*guest::Element<u32_be>(entries, first + 4)));
        scroll = kCardsScrollB;
      } else {
        FillCarCard(g, reinterpret_cast<MovieGroup*>(spare),
                    At<CarDealerEntry>(*guest::Element<u32_be>(entries, first - 1)));
      }
      UiMoviePlayNamed(g, movie, scroll, 0, 0, 0, 0);
      CarDealerSetScrollArrows(int32_t(first), int32_t(count));
    }
    HelpLineSet(g, EntryCarId(first + row) + kCarHelp);
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition8 (sub_82182E68): back from the car's actions: their highlight
// and animation 34 finished, animation 153, the kind menu opened on the
// kind picked, header texts 1 and 0; once the movie is done, to page 0
// through step 1.
bool CarDealerTransition8(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kActionHighlight + int32_t(DealerMenu()->selection));
    UiMovieFinishNamed(g, movie, 34);
    UiMoviePlayNamed(g, movie, 153, 0, 0, 0, 0);
    CarDealerList* dealer = Dealer();
    dealer->unknown_40 = uint32_t(dealer->unknown_44);
    CarDealerOpenListMenu(g);
    CarDealerSetHeader(1, 0);
    *started = 1;
  }
  if (MovieDone(g, movie)) {
    LeaveFor(0, 1);
  }
  return false;
}

// Transition14 (sub_821830D0): back from the colors: the row's highlight and
// animations 86 and 87 finished, animation 154, the car list opened; once
// the movie is done, to page 1 through step 6.
bool CarDealerTransition14(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kRowHighlight + int32_t(DealerMenu()->selection));
    UiMovieFinishNamed(g, movie, 86);
    UiMovieFinishNamed(g, movie, 87);
    UiMoviePlayNamed(g, movie, 154, 0, 0, 0, 0);
    CarDealerOpenCarList(g);
    *started = 1;
  }
  if (MovieDone(g, movie)) {
    LeaveFor(1, 6);
  }
  return false;
}

// Transition15 (sub_821831C0): to the colors: the row's highlight and
// animations 86 and 87 finished, animation 152, the colors opened from their
// top, header texts 1 and 2.
bool CarDealerTransition15(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, kRowHighlight + int32_t(DealerMenu()->selection));
    UiMovieFinishNamed(g, movie, 86);
    UiMovieFinishNamed(g, movie, 87);
    UiMoviePlayNamed(g, movie, 152, 0, 0, 0, 0);
    Dealer()->color_row = 0;
    Dealer()->color_first_row = 0;
    CarDealerOpenColors(g);
    CarDealerSetHeader(1, 2);
    *started = 1;
  }
  return MovieDone(g, movie);
}

// Transition17 (sub_82181EC8): the color menu moved: the color kept, the
// highlight moved, the stand's car shown in it (GarageStage::
// ShowCarByIdWithClass, sub_82180BE0); a stepping menu plays the colors'
// scroll step, else the color bar is set; if the list scrolled, the
// swatches redrawn and their scroll animation played.
bool CarDealerTransition17(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t row = DealerMenu()->selection;
    const uint32_t previous = DealerMenu()->previous_selection;
    const MenuList* menu = DealerMenu();
    const uint32_t first = menu->unknown_4[0];
    const int32_t scrolled = int32_t(first - menu->unknown_4[1]);
    Dealer()->color_row = row;
    Dealer()->color_first_row = first;
    UiMovieFinishNamed(g, movie, kColorHighlight + int32_t(previous));
    PlayLooped(g, movie, kColorHighlight + int32_t(row));
    UiMovieFinishNamed(g, movie, kColorScrollUp);
    UiMovieFinishNamed(g, movie, kColorScrollDown);
    g.Call(sub_82180BE0, first + row);
    menu = DealerMenu();
    if (menu->unknown_32 == 0) {
      const int32_t step = int32_t(menu->unknown_24[0]);
      if (step > 0) {
        UiMoviePlayNamed(g, movie, kColorScrollDown, 0, 0, 0, 0);
      } else if (step < 0) {
        UiMoviePlayNamed(g, movie, kColorScrollUp, 0, 0, 0, 0);
      }
    } else {
      CarDealerSetColorBar(int32_t(row * 32 + 3));
    }
    if (scrolled != 0) {
      CarDealerShowSwatches(g);
      UiMovieFinishNamed(g, movie, kCardsScrollA);
      UiMovieFinishNamed(g, movie, kCardsScrollB);
      UiMoviePlayNamed(g, movie, scrolled < 0 ? kSwatchesScrollB : kSwatchesScrollA, 0, 0, 0, 0);
    }
    *started = 1;
  }
  RunDealerMovie(g, movie);
  return true;
}

// Transition18 (sub_821832B0): back from the colors to the car: the color's
// highlight finished, animation 155, the car's page opened, its help line,
// header texts 2 and 1; once the movie is done, to page 2 through step 11.
bool CarDealerTransition18(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t row = DealerMenu()->selection;
    const CarDealerList* dealer = Dealer();
    const uint32_t car_id = EntryCarId(uint32_t(dealer->first + dealer->offset));
    UiMovieFinishNamed(g, movie, kColorHighlight + int32_t(row));
    UiMoviePlayNamed(g, movie, 155, 0, 0, 0, 0);
    CarDealerOpenCar(g);
    HelpLineSet(g, car_id + kCarHelp);
    CarDealerSetHeader(2, 1);
    *started = 1;
  }
  if (MovieDone(g, movie)) {
    LeaveFor(2, 11);
  }
  return false;
}

// Transition20 (sub_821833C8): animation 157, the colors opened, header
// texts 3 and 2; once the movie is done, to page 3 through step 16.
bool CarDealerTransition20(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMoviePlayNamed(g, movie, 157, 0, 0, 0, 0);
    CarDealerOpenColors(g);
    CarDealerSetHeader(3, 2);
    *started = 1;
  }
  if (MovieDone(g, movie)) {
    LeaveFor(3, 16);
  }
  return false;
}

namespace {

// The transitions by their step (Update's table, written on its frame).
constexpr uint32_t kTransitionAddresses[22] = {
    0x82182B20, 0x8217FB28, 0x82181A88, 0x8217FC58, 0x82182C50, 0x82182D10,
    0x8217FD00, 0x82181C90, 0x82182E68, 0x82182F68, 0x82183028, 0x8217FDC0,
    0x8217FEB0, 0x82181E18, 0x821830D0, 0x821831C0, 0x8217FFB0, 0x82181EC8,
    0x821832B0, 0x82182060, 0x821833C8, 0x82182118};

// A step past 21 runs nothing (the original calls a word of its frame).
bool RunTransition(Guest& g, int32_t step, u32_be* started) {
  switch (step) {
    case 0: return CarDealerTransition0(g, started);
    case 1: return CarDealerTransition1(g, started);
    case 2: return CarDealerTransition2(g, started);
    case 3: return CarDealerTransition3(g, started);
    case 4: return CarDealerTransition4(g, started);
    case 5: return CarDealerTransition5(g, started);
    case 6: return CarDealerTransition6(g, started);
    case 7: return CarDealerTransition7(g, started);
    case 8: return CarDealerTransition8(g, started);
    case 9: return CarDealerTransition9(g, started);
    case 10: return CarDealerTransition10(g, started);
    case 11: return CarDealerTransition11(g, started);
    case 12: return CarDealerTransition12(g, started);
    case 13: return CarDealerTransition13(g, started);
    case 14: return CarDealerTransition14(g, started);
    case 15: return CarDealerTransition15(g, started);
    case 16: return CarDealerTransition16(g, started);
    case 17: return CarDealerTransition17(g, started);
    case 18: return CarDealerTransition18(g, started);
    case 19: return CarDealerTransition19(g, started);
    case 20: return CarDealerTransition20(g, started);
    case 21: return CarDealerTransition21(g, started);
    default: return false;
  }
}

// The page the stand isn't kept on (the dealer's closing page).
constexpr int32_t kClosingPage = 4;
// The stand's draw word for a loaded car.
constexpr uint32_t kStandLoadedWord = 55;

}  // namespace

// CarDealer::Update (sub_821834B0): runs the pending step (a step below -1
// ends at once; none runs the movie unless on the closing page); then, while
// the stand shows the list's car, the busy sign follows the stand's loading
// (sub_82177C30), the model is reloaded until it loads (then the stand's
// sub_8217DFF0 and the color's car shown, GarageStage::ShowCarById
// sub_82180B40), else the stand steps (sub_8217DD48, wrapped by subtick).
void CarDealerUpdate(Guest& g) {
  guest::StackFrame frame(g.ctx, 320);
  g.Call(sub_821611F0, 100u, 30u, 0u, 0x82009E40u);  // Does nothing.
  UiMovie* movie = Movie();
  u32_be* table = At<u32_be>(frame.Local(96));
  for (size_t i = 0; i < std::size(kTransitionAddresses); i++) {
    table[i] = kTransitionAddresses[i];
  }
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == -1) {
    if (pages->page != kClosingPage) {
      RunDealerMovie(g, movie);
    }
  } else if (step < 0 || RunTransition(g, step, &pages->unknown_24)) {
    FinishTransition(Pages());
  }
  CarDealerList* dealer = Dealer();
  if (dealer->stand_shown != 0 && Pages()->page != kClosingPage) {
    const bool loading = g.Call(sub_82177C30, StandStage()) != 0;
    if (loading) {
      if (Dealer()->busy_shown == 0) {
        CarDealerShowBusy(g);
        Dealer()->busy_shown = 1;
      }
    } else if (Dealer()->busy_shown != 0) {
      CarDealerHideBusy(g, false);
      Dealer()->busy_shown = 0;
    }
    if (Dealer()->stand_loaded == 0) {
      const uint32_t block = g.Call(sub_82158AD0, EntryCarId(uint32_t(Dealer()->first + Dealer()->offset)));
      Dealer()->stand_loaded = g.Call(sub_8217D768, StandStage(), block);
      if (Dealer()->stand_loaded != 0) {
        g.Call(sub_8217DFF0, StandStage(), kStandLoadedWord);
        g.Call(sub_82180B40, Dealer()->color_first_row + Dealer()->color_row);  // GarageStage::ShowCarById
      }
    } else {
      g.Call(sub_8217DD48, StandStage(), 0u, 1u);
    }
  } else if (dealer->busy_shown != 0) {
    CarDealerHideBusy(g, true);
    Dealer()->busy_shown = 0;
  }
}

namespace {

// InitStates' machine states: 0 creates, 1 opens the movie, 2 waits for it,
// 4 starts, 5 runs, 7 destroys, 8 waits to leave, 9 waits for the mode, 10
// closes after the first race.
constexpr uint32_t kStateCreate = 0;
constexpr uint32_t kStateLoad = 2;
constexpr uint32_t kStateRun = 5;
constexpr uint32_t kStateDestroyed = 6;
constexpr uint32_t kStateLeave = 8;

// The run state's messages (the pages' and dialogs' messages to the screen).
constexpr uint32_t kMessage26 = 26;
constexpr uint32_t kMessage29 = 29;
constexpr uint32_t kDetailClosed = 30;
constexpr uint32_t kDetailDone = 31;
constexpr uint32_t kYes = 38;
constexpr uint32_t kNo = 39;
constexpr uint32_t kMessage40 = 40;
constexpr uint32_t kMessage41 = 41;
constexpr uint32_t kDialogDone = 42;
constexpr uint32_t kMessage10 = 10;

// The machine's handlers before and after the run state's message 50 (which
// has no handler, see AddEmptyOnFrame), and where InitStates builds and
// copies their functors on its 1,632-byte frame.
constexpr uint32_t kInitFrame = 1632;
constexpr Transition kDealerTransitions[] = {
    {kStateCreate, ScreenMessage::kDraw, 0x8217EC58, 0},           // Create
    {kStateOpen, ScreenMessage::kDraw, 0x8217EAF8, kStateLoad},    // OpenMovie
    {kStateLoad, ScreenMessage::kDraw, 0x8217EE10, 0},             // WaitForLoad
    {kStateStart, ScreenMessage::kDraw, 0x82182A30, kStateRun},    // Start
    {kStateRun, ScreenMessage::kDraw, 0x821829A0, 0},              // UpdatePage
    {kStateRun, ScreenMessage::kTick, 0x821834B0, 0},              // Update
    {kStateRun, kMessage26, 0x82180F28, 0},                        // OnMessage26
    {kStateRun, kMessage40, 0x8217EB08, 0},                        // OnMessage40
    {kStateRun, kDetailClosed, 0x8217EB20, 0},                     // CloseDetail
    {kStateRun, kMessage29, 0x82180F70, 0},
    {kStateRun, kDetailDone, 0x8217EB38, 0},                       // AfterDetail
    {kStateRun, kYes, 0x8217F858, 0},                              // OnYes
    {kStateRun, kNo, 0x8217EBC0, 0},                               // OnNo
    {kStateRun, kMessage41, 0x8217EBC0, 0},                        // OnNo
    {kStateRun, kDialogDone, 0x82181010, 0},                       // OnDialogDone
    {kStateRun, kUnloadMessage, 0x8217F5A8, kStateLeave},          // Unload
};
constexpr FunctorSlots kDealerSlots[] = {
    {132, 804}, {772, 900}, {484, 1220}, {228, 964}, {740, 1476}, {292, 1028},
    {548, 1284}, {356, 1092}, {676, 1412}, {420, 1156}, {612, 836}, {164, 868},
    {196, 932}, {260, 996}, {324, 1060}, {388, 1124}};
constexpr Transition kDealerTransitions2[] = {
    {kStateLeave, ScreenMessage::kWaitDone, 0x8217F6B0, 0},        // Leave
    {kStateWait, kMessage10, 0x821BA140, 0},
    {kStateRun, ScreenMessage::kClose, 0x8217F728, 0},             // Close
    {kStateWait, ScreenMessage::kClose, 0x8217F728, 0},
    {kStateClosed, ScreenMessage::kClose, 0x8217ED60, kStateDestroyed},  // Destroy
    {kStateFirstRace, ScreenMessage::kClose, 0x8217F728, 0},
};
constexpr FunctorSlots kDealerSlots2[] = {{452, 1252}, {516, 1316}, {580, 1380},
                                          {644, 1444}, {708, 1508}, {100, 1348}};

// StateTable::Add of a transition with no handler (the empty functor) on
// InitStates' frame: only the functor's vtable is written; its other words
// are the frame's, copied unwritten as the original copies them.
void AddEmptyOnFrame(Guest& g, StateTable* machine, uint32_t state, uint32_t message,
                     uint32_t next_state, FunctorSlots slots, uint32_t frame_bytes) {
  constexpr size_t kFunctorWords = 6;
  guest::StackFrame frame(g.ctx, frame_bytes);
  const uint32_t built = frame.Local(slots.built);
  const uint32_t copy = frame.Local(slots.copy);
  *At<u32_be>(built - 4) = built;
  u32_be* functor = At<u32_be>(built);
  functor[0] = HandlerVtables::kEmpty;
  u32_be* copied = At<u32_be>(copy);
  for (size_t w = 0; w < kFunctorWords; w++) {
    copied[w] = uint32_t(functor[w]);
  }
  *At<u32_be>(copy - 4) = copy;
  copied[kFunctorWords] = next_state;
  StateKey* key = At<StateKey>(frame.Local(80));
  key->words[0] = state;
  key->words[1] = message;
  key->words[2] = 0;
  key->words[3] = 0;
  AddState(machine, *key, *At<Handler>(copy - 4));
}

}  // namespace

// CarDealer::InitStates (sub_821837D0): the screen's machine, in the
// original's order (the run state's message 50, the dealer done, goes to
// state 10 with no handler). The machine's state is left as it is.
void CarDealerInitStates(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kDealerTransitions, kDealerSlots, kInitFrame);
  AddEmptyOnFrame(g, &screen->machine, kStateRun, kDoneMessage, kStateFirstRace, {1540, 1188},
                  kInitFrame);
  AddTransitionsOnFrame(g, screen, kDealerTransitions2, kDealerSlots2, kInitFrame);
}

}  // namespace game

#define SBX_CAR_DEALER_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                \
  if (!game::On()) {                  \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  guest::Guest g(ctx, base);

namespace {
using guest::At;
using namespace game;
}  // namespace

// Swatch::SetColor: r3 the row, r4 the record. Called from
// src/hooks/paint_swatches.cpp's wrapper.
void hooks::NativeCarScreens_SetSwatchColor(PPCContext& ctx, uint8_t* base) {
  if (!game::On()) {
    __imp__sub_8217F160(ctx, base);
    return;
  }
  CarDealerSetSwatchColor(At<MovieGroup>(ctx.r3.u32), At<SwatchRecord>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8217EAF8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EAF8)
  ctx.r3.u64 = CarDealerOpenMovie(g);
}

extern "C" REX_FUNC(sub_8217EB08) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EB08)
  CarDealerOnMessage40();
}

extern "C" REX_FUNC(sub_8217EB20) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EB20)
  CarDealerCloseDetail();
}

extern "C" REX_FUNC(sub_8217EBC0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EBC0)
  CarDealerOnNo();
}

extern "C" REX_FUNC(sub_8217EB38) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EB38)
  CarDealerAfterDetail();
}

extern "C" REX_FUNC(sub_82180F28) {
  SBX_CAR_DEALER_FALLBACK(sub_82180F28)
  ctx.r3.u64 = CarDealerOnMessage26();
}

// r3 the mode (its dispatcher).
extern "C" REX_FUNC(sub_8217FA88) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FA88)
  CarDealerPage4(At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217FAD8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FAD8)
  CarDealerPage5(At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82180AD8) {
  SBX_CAR_DEALER_FALLBACK(sub_82180AD8)
  CarDealerSetHeader(ctx.r3.u32, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8217F448) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F448)
  CarDealerShowBusy(g);
}

extern "C" REX_FUNC(sub_8217F4C8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F4C8)
  CarDealerHideBusy(g, false);
}

extern "C" REX_FUNC(sub_8217F530) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F530)
  CarDealerHideBusy(g, true);
}

extern "C" REX_FUNC(sub_8217F220) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F220)
  CarDealerReloadStandModel(g);
}

extern "C" REX_FUNC(sub_8217F1A8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F1A8)
  CarDealerCheckLimits();
}

extern "C" REX_FUNC(sub_8217F2A0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F2A0)
  CarDealerBuildLists(g);
}

extern "C" REX_FUNC(sub_8217EBD8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EBD8)
  CarDealerStartFirstRace(g);
}

// r3 the screen, r4 the mode.
extern "C" REX_FUNC(sub_8217F6B0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F6B0)
  CarDealerLeave(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8217EC58) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EC58)
  CarDealerCreate(g, At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217ED60) {
  SBX_CAR_DEALER_FALLBACK(sub_8217ED60)
  CarDealerDestroy(g, At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217EE10) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EE10)
  CarDealerWaitForLoad(At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217F5A8) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F5A8)
  CarDealerUnload(g, At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217F728) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F728)
  CarDealerClose(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8217F858) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F858)
  CarDealerOnYes(g);
}

extern "C" REX_FUNC(sub_82180048) {
  SBX_CAR_DEALER_FALLBACK(sub_82180048)
  CarDealerSetKindBar(ctx.r3.s32);
}

extern "C" REX_FUNC(sub_82180620) {
  SBX_CAR_DEALER_FALLBACK(sub_82180620)
  CarDealerSetColorBar(ctx.r3.s32);
}

extern "C" REX_FUNC(sub_82180C80) {
  SBX_CAR_DEALER_FALLBACK(sub_82180C80)
  CarDealerSetScrollArrows(ctx.r3.s32, ctx.r4.s32);
}

// r3, r5, r7 the icons; r4, r6, r8 the labels.
extern "C" REX_FUNC(sub_821809E0) {
  SBX_CAR_DEALER_FALLBACK(sub_821809E0)
  ctx.r3.u64 = CarDealerSetPrompts({ctx.r3.s32, ctx.r5.s32, ctx.r7.s32}, {ctx.r4.s32, ctx.r6.s32, ctx.r8.s32});
}

extern "C" REX_FUNC(sub_82180278) {
  SBX_CAR_DEALER_FALLBACK(sub_82180278)
  CarDealerSetNameTexts(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82180308) {
  SBX_CAR_DEALER_FALLBACK(sub_82180308)
  CarDealerSetPriceTexts(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_82180398) {
  SBX_CAR_DEALER_FALLBACK(sub_82180398)
  ShowSpecTexts(g, Movie(), At<DealerSpecTexts>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821804D0) {
  SBX_CAR_DEALER_FALLBACK(sub_821804D0)
  CarDealerShowCarInfo(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_82180570) {
  SBX_CAR_DEALER_FALLBACK(sub_82180570)
  CarDealerShowSwatches(g);
}

extern "C" REX_FUNC(sub_82180840) {
  SBX_CAR_DEALER_FALLBACK(sub_82180840)
  CarDealerShowDriveDialog(g);
}

extern "C" REX_FUNC(sub_82180930) {
  SBX_CAR_DEALER_FALLBACK(sub_82180930)
  CarDealerShowFirstCarDialog(g);
}

extern "C" REX_FUNC(sub_82197948) {
  SBX_CAR_DEALER_FALLBACK(sub_82197948)
  HelpLineSet(g, ctx.r3.u32);
}

// r4 the mode.
extern "C" REX_FUNC(sub_821829A0) {
  SBX_CAR_DEALER_FALLBACK(sub_821829A0)
  CarDealerUpdatePage(g, At<MessageDispatcher>(ctx.r4.u32));
}

// Page0 to Page3: r3 the mode.
extern "C" REX_FUNC(sub_8217EE80) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EE80)
  CarDealerPage0(g);
}

extern "C" REX_FUNC(sub_821812D8) {
  SBX_CAR_DEALER_FALLBACK(sub_821812D8)
  CarDealerPage1(g, At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821814B0) {
  SBX_CAR_DEALER_FALLBACK(sub_821814B0)
  CarDealerPage2(g, At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8217F900) {
  SBX_CAR_DEALER_FALLBACK(sub_8217F900)
  CarDealerPage3(g, At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82181978) {
  SBX_CAR_DEALER_FALLBACK(sub_82181978)
  CarDealerFillStatus(g);
}

extern "C" REX_FUNC(sub_8217EFD0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217EFD0)
  CarDealerSetUpSpecSheet(g);
}

extern "C" REX_FUNC(sub_82180D18) {
  SBX_CAR_DEALER_FALLBACK(sub_82180D18)
  CarDealerBuy(g);
}

// r4 the mode.
extern "C" REX_FUNC(sub_82181010) {
  SBX_CAR_DEALER_FALLBACK(sub_82181010)
  CarDealerOnDialogDone(g, At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_821821E8) {
  SBX_CAR_DEALER_FALLBACK(sub_821821E8)
  CarDealerOpenListMenu(g);
}

extern "C" REX_FUNC(sub_82182338) {
  SBX_CAR_DEALER_FALLBACK(sub_82182338)
  CarDealerOpenCarList(g);
}

extern "C" REX_FUNC(sub_82182500) {
  SBX_CAR_DEALER_FALLBACK(sub_82182500)
  CarDealerOpenCar(g);
}

extern "C" REX_FUNC(sub_82182650) {
  SBX_CAR_DEALER_FALLBACK(sub_82182650)
  CarDealerOpenColors(g);
}

extern "C" REX_FUNC(sub_82182A30) {
  SBX_CAR_DEALER_FALLBACK(sub_82182A30)
  CarDealerStart(g);
}

// The transitions: r3 the started word; r3 answers done.
extern "C" REX_FUNC(sub_8217FB28) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FB28)
  ctx.r3.u64 = CarDealerTransition1(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8217FC58) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FC58)
  ctx.r3.u64 = CarDealerTransition3(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8217FD00) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FD00)
  ctx.r3.u64 = CarDealerTransition6(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8217FDC0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FDC0)
  ctx.r3.u64 = CarDealerTransition11(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8217FEB0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FEB0)
  ctx.r3.u64 = CarDealerTransition12(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8217FFB0) {
  SBX_CAR_DEALER_FALLBACK(sub_8217FFB0)
  ctx.r3.u64 = CarDealerTransition16(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82181E18) {
  SBX_CAR_DEALER_FALLBACK(sub_82181E18)
  ctx.r3.u64 = CarDealerTransition13(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182060) {
  SBX_CAR_DEALER_FALLBACK(sub_82182060)
  ctx.r3.u64 = CarDealerTransition19(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182118) {
  SBX_CAR_DEALER_FALLBACK(sub_82182118)
  ctx.r3.u64 = CarDealerTransition21(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82183028) {
  SBX_CAR_DEALER_FALLBACK(sub_82183028)
  ctx.r3.u64 = CarDealerTransition10(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182F68) {
  SBX_CAR_DEALER_FALLBACK(sub_82182F68)
  ctx.r3.u64 = CarDealerTransition9(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182C50) {
  SBX_CAR_DEALER_FALLBACK(sub_82182C50)
  ctx.r3.u64 = CarDealerTransition4(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182B20) {
  SBX_CAR_DEALER_FALLBACK(sub_82182B20)
  ctx.r3.u64 = CarDealerTransition0(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82181A88) {
  SBX_CAR_DEALER_FALLBACK(sub_82181A88)
  ctx.r3.u64 = CarDealerTransition2(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182D10) {
  SBX_CAR_DEALER_FALLBACK(sub_82182D10)
  ctx.r3.u64 = CarDealerTransition5(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82181C90) {
  SBX_CAR_DEALER_FALLBACK(sub_82181C90)
  ctx.r3.u64 = CarDealerTransition7(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82182E68) {
  SBX_CAR_DEALER_FALLBACK(sub_82182E68)
  ctx.r3.u64 = CarDealerTransition8(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821830D0) {
  SBX_CAR_DEALER_FALLBACK(sub_821830D0)
  ctx.r3.u64 = CarDealerTransition14(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821831C0) {
  SBX_CAR_DEALER_FALLBACK(sub_821831C0)
  ctx.r3.u64 = CarDealerTransition15(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82181EC8) {
  SBX_CAR_DEALER_FALLBACK(sub_82181EC8)
  ctx.r3.u64 = CarDealerTransition17(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821832B0) {
  SBX_CAR_DEALER_FALLBACK(sub_821832B0)
  ctx.r3.u64 = CarDealerTransition18(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821833C8) {
  SBX_CAR_DEALER_FALLBACK(sub_821833C8)
  ctx.r3.u64 = CarDealerTransition20(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821834B0) {
  SBX_CAR_DEALER_FALLBACK(sub_821834B0)
  CarDealerUpdate(g);
}

// r3 the screen.
extern "C" REX_FUNC(sub_821837D0) {
  SBX_CAR_DEALER_FALLBACK(sub_821837D0)
  CarDealerInitStates(g, At<FrontEndScreen>(ctx.r3.u32));
}

// The car cards and the spec sheet (--native_front_end).
#define SBX_CAR_CARDS_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();                \
  if (!SBX_GET(native_front_end)) {   \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  guest::Guest g(ctx, base);

// CarCard::Fill: r3 the card, r4 the list entry.
extern "C" REX_FUNC(sub_821800B8) {
  SBX_CAR_CARDS_FALLBACK(sub_821800B8)
  FillCarCard(g, At<MovieGroup>(ctx.r3.u32), At<CarDealerEntry>(ctx.r4.u32));
}

// CarCards::FillAll
extern "C" REX_FUNC(sub_821801E8) {
  SBX_CAR_CARDS_FALLBACK(sub_821801E8)
  FillCarCards(g);
}

// CarCard::FillDetail
extern "C" REX_FUNC(sub_82180690) {
  SBX_CAR_CARDS_FALLBACK(sub_82180690)
  FillCarDetail(g);
}

// CarDetail::Open: r4 the screen's dispatcher.
extern "C" REX_FUNC(sub_82180F70) {
  SBX_CAR_CARDS_FALLBACK(sub_82180F70)
  OpenCarDetail(g, At<MessageDispatcher>(ctx.r4.u32));
}
