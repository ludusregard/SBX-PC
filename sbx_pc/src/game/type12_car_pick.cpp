// The type 12 mode's car pick (screen 1): three car
// lists (the road cars, the other unlocked cars, the garage) on UI movie 33,
// the car's sheet and colors on movie 34, the car on the garage stand. Its
// state is a block of objects VirtualAlloc'd by its Create (type12_mode.h).

#include "base/float_convert.h"
#include "game/car_registry.h"
#include "game/car_screens.h"
#include "game/menu.h"
#include "game/race_states.h"
#include "game/type12_mode.h"

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/career.h"
#include "game/front_end_movies.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/physics.h"
#include "game/race_setup.h"
#include "game/stand_models.h"
#include "game/type67_modes.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "game/units.h"

#include <cmath>
#include <cstring>
#include <iterator>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;


// ---- Shared helpers

constexpr uint32_t kListMovie = 33;
constexpr uint32_t kSheetMovie = 34;
constexpr uint32_t kListAsset = 22579;
constexpr uint32_t kSheetAsset = 22588;
constexpr int32_t kFadeInPasses = 5;    // [0x82001BE4]
constexpr int32_t kFadeOutPasses = 15;  // [0x82001BE8]

// The profile request's kind for the lobby (writable; read by another screen).
constexpr uint32_t kRequestKind = 0x8280F1BC;
// The online player's car as the pick hands it on: a SavedCar copy, the
// garage flag, and the record whose +160 and +216 are set ([it]).
constexpr uint32_t kOnlineCar = 0x8280F688;
constexpr uint32_t kOnlineRecord = 0x8280FE38;
constexpr uint32_t kOnlineCarFromGarage = 0x8280FE3C;
constexpr uint32_t kNetState = 0x826B6574;
// kModesWords[4]: set when the pick's page 8 asks request kind 2.
constexpr uint32_t kModesWord4 = 0x826AA830;
// The color steps' named animations: the cursor's and the swatches' (nine each, writable).
constexpr uint32_t kColorCursorAnimations = 0x82627A88;
constexpr uint32_t kColorSwatchAnimations = 0x82627AAC;

// The messages the screen posts.
struct CarPickMessage {
  static constexpr uint32_t kNotice = 5;
  static constexpr uint32_t kRequest = 9;
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kOffline = 12;
  static constexpr uint32_t kOnline = 13;
  static constexpr uint32_t kAskProfile = 19;
  static constexpr uint32_t kPicked = 21;
  static constexpr uint32_t kSheet = 34;
};

struct CarPickState {
  static constexpr uint32_t kOpenMovie = 1;
  static constexpr uint32_t kShow = 4;
  static constexpr uint32_t kLeaving = 7;
  static constexpr uint32_t kWaiting = 9;
  static constexpr uint32_t kLeaveMode = 14;
  static constexpr uint32_t kLeaveMode2 = 15;
};

ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kCarPickPages)); }
MenuCursor* ListCursor() { return At<MenuCursor>(*At<u32_be>(kCarPickListCursor)); }
MenuCursor* CarCursor() { return At<MenuCursor>(*At<u32_be>(kCarPickCarCursor)); }
MenuCursor* SheetCursor() { return At<MenuCursor>(*At<u32_be>(kCarPickSheetCursor)); }
MenuCursor* ColorCursor() { return At<MenuCursor>(*At<u32_be>(kCarPickColorCursor)); }
Type12CarPickData* Data() { return At<Type12CarPickData>(*At<u32_be>(kCarPickData)); }

Type12CarList* PickedList() { return At<Type12CarList>(Data()->list); }
Type12CarEntry* EntryAt(uint32_t index) {
  return At<Type12CarEntry>(*Element<u32_be>(AddressOf(PickedList()->entries), index));
}
// The car under the car cursor.
Type12CarEntry* CursorEntry() { return EntryAt(uint32_t(int32_t(CarCursor()->row))); }

constexpr int32_t kGarageList = 2;

GarageStageHolder* StandHolder() {
  return At<StandScreens>(*At<u32_be>(kStandScreens))->holder.get();
}

UiMovie* ListMovie() { return FindMovie(kListMovie); }
UiMovie* SheetMovie() { return FindMovie(kSheetMovie); }

void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieShowNode(movie, scene, child);  // UiMovie::ShowNode
}
void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieHideNode(movie, scene, child);  // UiMovie::HideNode
}
void ShowOrHide(Guest& g, UiMovie* movie, bool show, int32_t scene, int32_t child) {
  if (show) {
    ShowNode(g, movie, scene, child);
  } else {
    HideNode(g, movie, scene, child);
  }
}
void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, child, entry);  // UiMovie::SetNodeTexture
}
void SetText(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t string,
             uint64_t argument = 0) {
  UiMovieSetText(g, movie, scene, child, string, argument, 0u, 0u, 0u);
}
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string);
}
// A scrolling text: shown from its start.
void SetScrollingText(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t string) {
  SetText(g, movie, scene, child, string);
  UiMovieScrollText(g, movie, scene, child, 1u);
  UiMovieRestartTextScroll(g, movie, scene, child);
}
bool NamedActive(Guest& g, UiMovie* movie, int32_t named) {
  return UiMovieIsNamedActive(movie, named) != 0;  // UiMovie::IsNamedActive
}
uint32_t Run(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}
void PlayLooped(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next = 0) {
  PlayNamed(g, movie, named, with_next);
  LoopLastStarted(g, movie);
}

// The list cursor's rows: the road cars always, the others when they have cars.
bool ListEnabled(Type12CarPickData* data, int32_t row) {
  if (row == 0) {
    return true;
  }
  return (row == 1 ? data->has_cars[0] : data->has_cars[1]) != 0;
}

// The lists without cars grayed on movie 33.
void GrayEmptyLists(Guest& g, UiMovie* movie) {
  if (Data()->has_cars[0] == 0) {
    SetNodeColor(g, movie, 4, 6, 2);
  }
  if (Data()->has_cars[1] == 0) {
    SetNodeColor(g, movie, 4, 7, 2);
  }
}

// A row of the car list: the car's picture, maker and names.
void SetCarRow(Guest& g, UiMovie* movie, MovieNode* row, const Type12CarEntry* entry) {
  MovieGroup* group = reinterpret_cast<MovieGroup*>(row);
  reinterpret_cast<MoviePicture*>(Child(group, 3))->texture_entry =
      uint32_t(CarPictureFrame(int32_t(uint32_t(entry->car_id))));
  SetNodeText(g, movie, Child(group, 5), 1935 + entry->spec.block2.unknown_129);
  SetNodeText(g, movie, Child(group, 6), CarString(CarText::kMaker, int32_t(uint32_t(entry->car_id))));
  SetNodeText(g, movie, Child(group, 7), CarString(CarText::kName, int32_t(uint32_t(entry->car_id))));
}

// The car's name under the lists (scene `scene`'s child 0).
void ShowCarName(Guest& g, UiMovie* movie, int32_t scene) {
  SetScrollingText(g, movie, scene, 0, CarString(CarText::kHelp, int32_t(uint32_t(CursorEntry()->car_id))));
}

// The node's y as the game sets it, from an integer.
void SetY(UiMovie* movie, int32_t scene, int32_t child, float y) {
  UiMovieFindNode(movie, scene, child)->y = y;
}

// ---- The sheet's figures (the spec sheet's data, race_screens.h)

// The spec's engine types 0 to 7 as the sheet's icons.
constexpr uint32_t kEngineIcons[8] = {6, 2, 3, 4, 6, 0, 1, 5};
constexpr uint32_t kTwo = 0x820021A8;          // 2.0
constexpr uint32_t kTorqueScale = 0x82009E00;  // 1 / 9.80665

using base::TruncateToInt32;

// The low word of a 64-bit truncation toward zero, held at the type's ends; 0 for a NaN.
uint32_t TruncateLow(double value) {
  int64_t whole;
  if (std::isnan(value) || value <= -9223372036854775808.0) {
    whole = INT64_MIN;
  } else if (value >= 9223372036854775808.0) {
    whole = INT64_MAX;
  } else {
    whole = int64_t(value);
  }
  return uint32_t(uint64_t(whole));
}

void SetEngineIcon(SpecSheetData* sheet, const SpecBlock2& spec) {
  if (spec.engine_type < 8) {
    sheet->engine_icon = kEngineIcons[spec.engine_type];
  }
}

// Type12CarPick::SheetFromEntry (sub_8226F200): an unlocked car's figures
// from its spec.
void SheetFromEntry(SpecSheetData* sheet, const Type12CarEntry* entry) {
  const SpecBlock2& spec = entry->spec.block2;
  sheet->opened_by = 1;
  sheet->figures[1] = int32_t(uint32_t(spec.words_72[0]));
  sheet->figures[2] = int32_t(uint32_t(spec.words_72[1]));
  sheet->figures[3] = int32_t(uint32_t(spec.words_72[3]));
  sheet->figures[4] = int32_t(uint32_t(spec.words_72[2]));
  sheet->car = entry->car_id;
  sheet->maker = spec.unknown_129;
  sheet->layout = spec.unknown_130;
  SetEngineIcon(sheet, spec);
  sheet->turbo = spec.turbo != 0 ? 1 : 0;
  sheet->displacement = spec.displacement;
  sheet->most_power = TruncateToInt32(double(float(spec.unknown_12)));
  sheet->most_power_rpm = TruncateToInt32(double(float(spec.unknown_16)));
  sheet->peak_torque = float(spec.unknown_20);
  sheet->peak_rpm = TruncateToInt32(double(float(spec.unknown_24)));
}

// Type12CarPick::SheetFromGarageCar (sub_8226F308): a garage car's figures
// from its working data and power curve, made on the original's 6,944-byte
// frame (the car data at +1152, the car at +3008, the curve at +80).
void SheetFromGarageCar(Guest& g, SpecSheetData* sheet, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 6944);
  CarData* data = At<CarData>(frame.Local(1152));
  Car* car = At<Car>(frame.Local(3008));
  PowerCurve* curve = At<PowerCurve>(frame.Local(80));
  CarDataConstruct(g, data);
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(saved), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  const SpecBlock2* spec = game::CarSpecSheet(car);  // Car::GetSpecSheet
  SetUpCarData(g, data, car);
  g.ctx.fpscr.disableFlushMode();
  const float wheels = float(data->axles[0].wheel_mass) + float(data->axles[1].wheel_mass);
  const float weight = float(std::fma(double(wheels), double(float(*At<f32_be>(kTwo))),
                                      double(float(data->mass))));
  sheet->opened_by = 1;
  std::memcpy(sheet->parts, &At<Car>(AddressOf(saved->car))->options, sizeof(sheet->parts));
  sheet->figures[0] = TruncateToInt32(double(float(saved->distance)));
  sheet->figures[1] = TruncateToInt32(double(weight));
  sheet->figures[2] = int32_t(uint32_t(spec->words_72[1]));
  sheet->figures[3] = int32_t(uint32_t(spec->words_72[3]));
  sheet->figures[4] = int32_t(uint32_t(spec->words_72[2]));
  sheet->car = At<Car>(AddressOf(saved->car))->car_id;
  sheet->maker = spec->unknown_129;
  sheet->layout = spec->unknown_130;
  SetEngineIcon(sheet, *spec);
  sheet->turbo = spec->turbo != 0 ? 1 : 0;
  sheet->displacement = spec->displacement;
  PowerCurveForEngine(g, curve, data->drivetrain);  // PowerCurve::FromEngine
  PowerCurveShift(g, curve, 0);
  g.ctx.fpscr.disableFlushMode();
  sheet->most_power = TruncateToInt32(double(float(curve->most_power)));
  sheet->most_power_rpm = TruncateToInt32(double(float(curve->most_power_rpm)));
  sheet->peak_torque = float(curve->peak_torque) * float(*At<f32_be>(kTorqueScale));
  sheet->peak_rpm = TruncateToInt32(double(float(curve->peak_rpm)));
}

// Type12CarPick::SheetCarData (sub_8226F978): the sheet's car data from a
// car with the model's stock settings, built on the original's 1,984-byte frame.
void SheetCarData(Guest& g, uint32_t car_data, const Type12CarEntry* entry) {
  guest::StackFrame frame(g.ctx, 1984);
  Car* car = At<Car>(frame.Local(80));
  race_setup::ClearCar(g, car);
  race_setup::SetModel(g, car, entry->car_id);
  CarDataFromGarageCar(g, AddressOf(car), car_data);  // CarData::FromGarageCar
}

SpecSheetData* SpecSheet() { return At<SpecSheetData>(*At<u32_be>(0x826C7F14)); }

// Type12CarPick::FillSheet (sub_82272128): the spec sheet's data for the car
// under the cursor.
void FillSpecSheet(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees' frames.
  SpecSheetData* sheet = SpecSheet();
  const uint32_t row = CarCursor()->row;
  if (uint32_t(int32_t(ListCursor()->row)) >= uint32_t(kGarageList)) {
    SavedCar* saved = &SaveDataOf(0)->garage.CarAt(row);
    SheetFromGarageCar(g, sheet, saved);
    CarDataFromGarageCar(g, AddressOf(saved), AddressOf(sheet->car_data));  // CarData::FromGarageCar
  } else {
    const Type12CarEntry* entry = EntryAt(row);
    SheetFromEntry(sheet, entry);
    SheetCarData(g, AddressOf(sheet->car_data), entry);
  }
}

// ---- Create and the lists

// Type12CarPick::ResetData (sub_8226F4E8)
void ResetData(Guest& g, Type12CarPickData* data) {
  data->shown = 0;
  data->unknown_4 = 0;
  data->unknown_8 = 1;
  data->model_made = 0;
  data->paint_count = 1;
  GarageCarReset(g, reinterpret_cast<GarageCar*>(&data->car));  // GarageCar::Reset
  data->has_cars[0] = 0;
  data->has_cars[1] = 0;
  data->list = 0;
  data->request = 0;
  data->stand_on = 0;
  data->unknown_2796 = 1;
  data->first_row = 0;
  data->cursor_row = 0;
  data->next_page = -1;
  data->next_step = -1;
  data->movie = 0;
  data->stand_car_shown = 0;
  data->unknown_2812 = 0;
}

uint32_t AllocCursor(Guest& g, int32_t last_row) {
  const uint32_t address = AllocPages(g, sizeof(MenuCursor));
  ResetCursor(At<MenuCursor>(address), last_row, 1);
  return address;
}

// Type12CarPick::Create (sub_8226F560)
void Create(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kCarPickPages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = kNoPage;
  *At<u32_be>(kCarPickListCursor) = AllocCursor(g, 2);
  *At<u32_be>(kCarPickCarCursor) = AllocCursor(g, 2);
  *At<u32_be>(kCarPickSheetCursor) = AllocCursor(g, 1);
  *At<u32_be>(kCarPickColorCursor) = AllocCursor(g, 1);
  const uint32_t data = AllocPages(g, sizeof(Type12CarPickData));
  *At<u32_be>(kCarPickData) = data;
  ResetData(g, At<Type12CarPickData>(data));
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  screen->machine.state =
      screen->open_at_start != 0 ? CarPickState::kOpenMovie : CarPickState::kWaiting;
}

// Type12CarPick::Destroy (sub_8226F768): states 14 or 15 when asked, then
// the objects freed.
void Destroy(Guest& g, FrontEndScreen* screen) {
  if (Data()->unknown_4 != 0) {
    screen->machine.state = CarPickState::kLeaveMode;
  }
  if (screen->unknown_9624 == 1) {
    screen->machine.state = CarPickState::kLeaveMode;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = CarPickState::kLeaveMode2;
  }
  for (uint32_t global : {kCarPickPages, kCarPickSheetCursor, kCarPickCarCursor,
                          kCarPickListCursor, kCarPickColorCursor, kCarPickData}) {
    FreePages(g, *At<u32_be>(global));
  }
  for (uint32_t global : {kCarPickSheetCursor, kCarPickCarCursor, kCarPickColorCursor,
                          kCarPickPages, kCarPickListCursor, kCarPickData}) {
    *At<u32_be>(global) = 0;
  }
}

// Type12CarPick::OpenMovie (sub_8226F1C8)
void OpenMovies(Guest& g) {
  UiMovieLoad(g, kListMovie, kListAsset);
  UiMovieLoad(g, kSheetMovie, kSheetAsset);
}

// Type12CarPick::WaitForMovie (sub_8226F850). The original prints a debug
// line every 30 calls (an empty function in this build).
void WaitForMovies(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && MovieLoaded(kListMovie) && MovieLoaded(kSheetMovie)) {
    screen->movie_loaded = 1;
  }
  u32_be& waits = *At<u32_be>(kCarPickWaits);
  waits = waits + 1;
  if (screen->movie_loaded != 0) {
    screen->machine.state =
        screen->open_at_start != 0 ? CarPickState::kWaiting : CarPickState::kShow;
  }
}

// Type12CarPick::BuildLists (sub_82272370): each unlocked car's spec into
// list 0 or 1 by its list byte (771; others freed), then each garage car's
// into list 2. The original walks a copy of the garage on its frame.
void BuildLists(Guest& g) {
  SaveData* save = SaveDataOf(0);
  Type12CarPickData* data = Data();
  for (Type12CarList& list : data->lists) {
    list.count = 0;
  }
  auto append = [](Type12CarList& list, uint32_t entry) {
    const uint32_t n = list.count;
    list.count = n + 1;
    *Element<u32_be>(AddressOf(list.entries), n) = entry;
  };
  constexpr int32_t kCarIds = 72;     // The stock cars; addon cars after them.
  constexpr uint32_t kListRoom = 64;  // Type12CarList's entries.
  ForEachCarId([&](int32_t id) {
    if (!CarUnlocked(save, id)) {
      return;
    }
    // Addon cars past a list's room are left out (logged once).
    if (id >= kCarIds) {
      const int8_t list = int8_t(CarSpecOf(uint32_t(id))->block2.uses_car0_parts);
      if ((list == 0 || list == 1) && !CarListHasRoom("the online car pick", Data()->lists[list].count, kListRoom)) {
        return;
      }
    }
    const uint32_t address = AllocPages(g, sizeof(Type12CarEntry));
    renderer::Memcpy(g, address, AddressOf(CarSpecOf(uint32_t(id))), uint32_t(sizeof(CarSpec)));  // memcpy
    Type12CarEntry* entry = At<Type12CarEntry>(address);
    // The spec's list byte (block 2's +131, also read as uses_car0_parts).
    const int8_t list = int8_t(entry->spec.block2.uses_car0_parts);
    entry->car_id = uint32_t(id);
    if (list == 0 || list == 1) {
      append(Data()->lists[list], address);
    } else {
      FreePages(g, address);
    }
  });
  SaveGarage& garage = save->garage;
  const uint32_t count = uint32_t(int32_t(int16_t(garage.list.count)));
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t address = AllocPages(g, sizeof(Type12CarEntry));
    const uint32_t car_id = At<Car>(AddressOf(garage.CarAt(i).car))->car_id;
    renderer::Memcpy(g, address, AddressOf(CarSpecOf(car_id)), uint32_t(sizeof(CarSpec)));  // memcpy
    At<Type12CarEntry>(address)->car_id = At<Car>(AddressOf(garage.CarAt(i).car))->car_id;
    append(Data()->lists[2], address);
  }
  if (Data()->lists[1].count != 0) {
    Data()->has_cars[0] = 1;
  }
  if (Data()->lists[2].count != 0) {
    Data()->has_cars[1] = 1;
  }
}

// Type12CarPick::SetUpListPage (sub_82270728): movie 33's texts and
// pictures, the data's page words and the four cursors reset.
void SetUpListPage(Guest& g) {
  UiMovie* movie = ListMovie();
  for (int32_t child = 5; child < 8; child++) {
    SetText(g, movie, 4, child, uint32_t(119 + child));
  }
  SetNodeTexture(g, movie, 1, 4, 0);
  SetNodeTexture(g, movie, 1, 5, 0);
  SetNodeTexture(g, movie, 1, 6, 1);
  SetNodeTexture(g, movie, 1, 7, 1);
  HideNode(g, movie, 1, 8);
  HideNode(g, movie, 1, 9);
  SetNodeTexture(g, movie, 7, 0, 0);
  SetNodeTexture(g, movie, 7, 1, 0);
  SetNodeTexture(g, movie, 0, 1, Data()->request);
  SetScrollingText(g, movie, 2, 0, 931 + uint32_t(int32_t(ListCursor()->row)));
  Type12CarPickData* data = Data();
  data->shown = 1;
  data->unknown_4 = 0;
  data->next_page = -1;
  data->next_step = -1;
  data->stand_on = 0;
  data->unknown_2796 = 1;
  data->first_row = 0;
  data->cursor_row = 0;
  data->movie = 0;
  data->stand_car_shown = 0;
  data->unknown_2812 = 0;
  ResetCursor(ListCursor(), 2, 1);
  ResetCursor(CarCursor(), 2, 1);
  ResetCursor(SheetCursor(), 1, 1);
  ResetCursor(ColorCursor(), 1, 1);
}

// Type12CarPick::Show (sub_82272840): the stand's model made, the lists
// built, the list page opened.
void Show(Guest& g) {
  GarageStageHolder* holder = StandHolder();
  if (holder->stage->has_model == 0) {
    GarageStageMakeModel(g, holder, 0u, 1u);  // GarageStage::MakeModel
  }
  BuildLists(g);
  SetUpListPage(g);
  StartTransition(Pages(), 0, 1, 0);
}

// ---- The car rows (movie 33, scene 5) and the sheet (movie 34)

// Type12CarPick::ShowCarRows (sub_82270A18): the four rows from the first
// shown, the more marker past four.
void ShowCarRows(Guest& g) {
  UiMovie* movie = ListMovie();
  const int32_t count = int32_t(uint32_t(PickedList()->count));
  for (int32_t i = 0; i < 4; i++) {
    ShowOrHide(g, movie, i < count, 5, i + 5);
  }
  ShowOrHide(g, movie, count > 4, 5, 1);
  for (int32_t i = 0; i < 4 && i < count; i++) {
    const uint32_t index = Data()->first_row + uint32_t(i);
    MovieNode* row = UiMovieFindNode(movie, 5, i + 5);
    SetCarRow(g, movie, row, EntryAt(index));
  }
}

// Type12CarPick::SetSpareRow (sub_82271088): row node 9 (the row scrolling
// in) shows the first row's car.
void SetSpareRow(Guest& g) {
  UiMovie* movie = ListMovie();
  const uint32_t count = PickedList()->count;
  const uint32_t first = Data()->first_row;
  const uint32_t index = count != 0 ? first % count : first;
  MovieNode* row = UiMovieFindNode(movie, 5, 9);
  SetCarRow(g, movie, row, EntryAt(index));
}

// The list tabs' cursor (sub_822711B8), the sheet cursor's (sub_82271B00),
// the list cursor's (sub_82272218), the sheet's (sub_82272288) and the
// colors' (sub_822722F8) y.
void SetTabCursorY(int32_t row) {
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(ListMovie(), -1, 4));
  Child(group, 0)->y = float(row * 40);
}
void SetSheetTabY(int32_t row) {
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(SheetMovie(), -1, 6));
  Child(group, 0)->y = float(row * 40);
}
void SetListCursorY(uint32_t y) { SetY(ListMovie(), 4, 0, float(y)); }
void SetSheetCursorY(uint32_t y) { SetY(SheetMovie(), 6, 0, float(y)); }
void SetColorCursorY(uint32_t y) { SetY(SheetMovie(), 21, 0, float(y + 6)); }

// Type12CarPick::FillSheet (sub_82270BA8): movie 34's figures for the car
// under the cursor: a garage car's from its working data (made on the
// original's 6,976-byte frame), an unlocked car's from its spec.
void FillSheet(Guest& g) {
  guest::StackFrame frame(g.ctx, 6976);
  UiMovie* movie = SheetMovie();
  const Type12CarEntry* entry = CursorEntry();
  const SpecBlock2& entry_spec = entry->spec.block2;
  SetText(g, movie, 13, 6, entry_spec.turbo != 0 ? 428 : 427);
  SetText(g, movie, 13, 5, 422 + uint32_t(entry_spec.unknown_130));
  const SavedCar* saved = &SaveDataOf(0)->garage.CarAt(CarCursor()->row);
  uint32_t displacement;
  uint32_t weight;
  float most_power;
  float torque;
  if (uint32_t(int32_t(ListCursor()->row)) >= uint32_t(kGarageList)) {
    CarData* data = At<CarData>(frame.Local(1168));
    Car* car = At<Car>(frame.Local(3024));
    PowerCurve* curve = At<PowerCurve>(frame.Local(96));
    CarDataConstruct(g, data);
    race_setup::InitCar(g, car);
    renderer::Memcpy(g, AddressOf(car), AddressOf(saved), SavedCar::kCarBytes);  // memcpy
    RefreshCar(g, *car);
    const SpecBlock2* spec = game::CarSpecSheet(car);  // Car::GetSpecSheet
    SetUpCarData(g, data, car);
    PowerCurveForEngine(g, curve, data->drivetrain);  // PowerCurve::FromEngine
    PowerCurveShift(g, curve, 0);
    g.ctx.fpscr.disableFlushMode();
    displacement = spec->displacement;
    const float wheels = float(data->axles[0].wheel_mass) + float(data->axles[1].wheel_mass);
    most_power = float(curve->most_power);
    torque = float(curve->peak_torque) * float(*At<f32_be>(kTorqueScale));
    weight = TruncateLow(double(float(std::fma(
        double(wheels), double(float(*At<f32_be>(kTwo))), double(float(data->mass))))));
  } else {
    displacement = entry_spec.displacement;
    most_power = float(entry_spec.unknown_12);
    weight = entry_spec.words_72[0];
    torque = float(entry_spec.unknown_20);
  }
  constexpr uint32_t kNumber = 8;
  SetText(g, movie, 13, 7, kNumber, displacement);
  SetText(g, movie, 13, 8, kNumber, units::ShownWeight(weight));
  SetText(g, movie, 13, 11, kNumber, units::ShownPower(uint32_t(TruncateToInt32(double(most_power)))));
  torque = float(units::ShownTorque(torque));
  g.ctx.f1.f64 = double(torque);  // The original also hands the figure in f1.
  SetText(g, movie, 13, 12, 437, std::bit_cast<uint64_t>(double(torque)));
  SetText(g, movie, -1, 15, 1935 + uint32_t(entry_spec.unknown_129));
  SetText(g, movie, -1, 16, CarString(CarText::kMaker, int32_t(uint32_t(entry->car_id))));
  SetText(g, movie, -1, 17, CarString(CarText::kName, int32_t(uint32_t(entry->car_id))));
  SetText(g, movie, 13, 9, 439);
  SetText(g, movie, 13, 10, 441);
  SetText(g, movie, 13, 13, 438);
  SetText(g, movie, 13, 14, 440);
}

// Type12CarPick::ShowColors (sub_82270E68): the car's paints (at most 8)
// as swatches on movie 34's scene 21.
void ShowColors(Guest& g) {
  constexpr uint32_t kTwoShadeValueBump = 0x82002FD4;
  constexpr uint32_t kValueBump = 0x82002FD8;
  constexpr float kByteToUnit = 1.0f / 255.0f;  // [0x820021C0]
  constexpr float kUnitToByte = 255.0f;         // [0x82000C54]
  UiMovie* movie = SheetMovie();
  for (int32_t child = 5; child < 14; child++) {
    HideNode(g, movie, 21, child);
  }
  const Type12CarEntry* entry = CursorEntry();
  int32_t count = int32_t(uint32_t(entry->spec.paints.unknown_268));
  if (count >= 9) {
    count = 8;
  }
  Data()->paint_count = uint32_t(count);
  g.ctx.fpscr.disableFlushMode();
  for (int32_t i = 0; i < count; i++) {
    const Paint& paint = entry->spec.paints.paints[i];
    const bool two_shade = paint.type == Paint::kTwoShade;
    const int32_t bump = int32_t(uint32_t(*At<u32_be>(two_shade ? kTwoShadeValueBump : kValueBump)));
    const int32_t raised = int32_t(paint.unknown_7) + bump;
    const int32_t value = raised < 0 ? 0 : (raised > 255 ? 255 : raised);
    const float hsv[3] = {float(double(int64_t(int32_t(uint32_t(paint.hue))))),
                          float(double(int64_t(paint.saturation))) * kByteToUnit,
                          float(double(int64_t(value))) * kByteToUnit};
    float rgb[4] = {};
    HsvToRgb(rgb, hsv);
    MovieGroup* swatch = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 21, i + 5));
    MovieNode* color = Child(swatch, 2);
    color->red = TruncateToInt32(double(rgb[0] * kUnitToByte));
    color->green = TruncateToInt32(double(rgb[1] * kUnitToByte));
    color->blue = TruncateToInt32(double(rgb[2] * kUnitToByte));
    ShowNode(g, movie, 21, i + 5);
  }
}

// Type12CarPick::SetUpSheet (sub_82272BA0)
void SetUpSheet(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees' frames.
  UiMovie* movie = SheetMovie();
  SetText(g, movie, 6, 5, 123);
  SetText(g, movie, 6, 6, 112);
  SetNodeTexture(g, movie, 3, 4, 0);
  SetNodeTexture(g, movie, 3, 5, 0);
  SetNodeTexture(g, movie, 3, 6, 1);
  SetNodeTexture(g, movie, 3, 7, 1);
  HideNode(g, movie, 3, 8);
  HideNode(g, movie, 3, 9);
  SetNodeTexture(g, movie, 2, 1, Data()->request);
  FillSheet(g);
  ShowColors(g);
  Data()->model_made = 0;
  Data()->stand_on = 1;
  ResetCursor(ColorCursor(), int32_t(Data()->paint_count - 1), 1);
}

// ---- The stand (sub_82271FA8, sub_82272040, sub_822725B8, sub_82272668)

void ShowStandCarAnimation(Guest& g) {
  UiMovie* movie = SheetMovie();
  FinishNamed(g, movie, 47);
  FinishNamed(g, movie, 48);
  PlayNamed(g, movie, 47);
  PlayLooped(g, movie, 46);
}

void HideStandCarAnimation(Guest& g) {
  UiMovie* movie = SheetMovie();
  FinishNamed(g, movie, 47);
  FinishNamed(g, movie, 48);
  PlayNamed(g, movie, 48);
  FinishNamed(g, movie, 46);
}

// Type12CarPick::ShowStandColor: the car under the cursor on the stand in
// paint `color`, built on the original's 4,016-byte frame (+80). The
// original also looks up the car scene's pool 7 object for the stage's
// model index and drops the answer.
void ShowStandColor(Guest& g, int32_t color) {
  GarageStageHolder* holder = StandHolder();
  guest::StackFrame frame(g.ctx, 4016);
  Car* car = At<Car>(frame.Local(80));
  const uint32_t car_id = CursorEntry()->car_id;
  race_setup::InitCar(g, car);
  race_setup::SetModel(g, car, car_id);
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  GarageStageSetPlates(holder, 0u);           // GarageStage::SetPlates
  GarageStageSetCarClass(g, holder, AddressOf(car), color);  // GarageStage::SetCarClass
}

// Type12CarPick::UpdateStand: while the sheet shows, the stand's car
// animation follows the stage, and the car's model is reloaded once.
void UpdateStand(Guest& g) {
  Type12CarPickData* data = Data();
  if (data->stand_on == 0 || Pages()->page == 1) {
    return;
  }
  // The original's 4,032-byte frame (the car at +80), for its callees' frames too.
  guest::StackFrame frame(g.ctx, 4032);
  GarageStageHolder* holder = StandHolder();
  const uint32_t ready = GarageStageIsBusy(g, holder);
  if (ready != 0) {
    if (Data()->stand_car_shown == 0) {
      ShowStandCarAnimation(g);
      Data()->stand_car_shown = 1;
    }
  } else if (Data()->stand_car_shown == 1) {
    HideStandCarAnimation(g);
    Data()->stand_car_shown = 0;
  }
  if (Data()->model_made != 0) {
    GarageStageSetDrawWord(g, holder, 1u);
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(holder), 0u, 1u);  // GarageStage::Step
    return;
  }
  const uint32_t car_id = CursorEntry()->car_id;
  const uint32_t block = CarModelBlock(car_id);  // CarModels::BlockOf
  Data()->model_made = GarageStageReloadModel(g, holder, block);  // GarageStage::ReloadModel
  if (Data()->model_made == 0) {
    return;
  }
  GarageStageHolder* stand = StandHolder();
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);
  int32_t color;
  uint32_t plates;
  if (ListCursor()->row == kGarageList) {
    renderer::Memcpy(g, AddressOf(car), AddressOf(&SaveDataOf(0)->garage.CarAt(CarCursor()->row)),
           SavedCar::kCarBytes);  // memcpy
    color = int16_t(uint16_t(car->unknown_0));
    plates = 1;
  } else {
    race_setup::SetModel(g, car, car_id);
    plates = 0;
    color = ColorCursor()->row;
  }
  GarageStageSetPlates(stand, plates);  // GarageStage::SetPlates
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  GarageStageSetCar(g, stand, AddressOf(car), color);  // GarageStage::SetCar
  GarageStageCommand(g, holder, 14u);
}

// ---- Draw's pages: (dispatcher, screen)

// Page 0 (sub_8226FF68): the three lists.
void ListsPage(Guest& g, MessageDispatcher*) {
  ScreenPages* pages = Pages();
  MenuCursor* cursor = ListCursor();
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    const int32_t row = ListCursor()->row;
    if (!ListEnabled(Data(), row)) {
      PlayMenuSound(g, 3);
      return;
    }
    PlayMenuSound(g, 0);
    Type12CarPickData* data = Data();
    data->list = AddressOf(&data->lists[uint32_t(row) < 2 ? row : 2]);
    ResetCursor(CarCursor(), int32_t(PickedList()->count - 1), 1);
    StartTransition(pages, 5, kNoPage, 4);
  } else if (MenuCursorPressed(g, cursor, kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(pages, 3, kNoPage, 8);
  }
  if (ListCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(pages, 2, kNoPage, 0);
  }
  GrayEmptyLists(g, ListMovie());
}

// Page 3 (sub_82270180): the car picked into the data's car (a garage car
// copied, else made from the model in the color picked), then message 21.
void TakeCarPage(Guest& g, MessageDispatcher* dispatcher) {
  SaveData* save = SaveDataOf(0);
  const uint32_t row = CarCursor()->row;
  Type12CarPickData* data = Data();
  const uint32_t car_id = EntryAt(row)->car_id;
  const int32_t color = ColorCursor()->row;
  GarageCarReset(g, reinterpret_cast<GarageCar*>(&data->car));  // GarageCar::Reset
  if (uint32_t(int32_t(ListCursor()->row)) >= uint32_t(kGarageList)) {
    save->garage.selected = row;
    renderer::Memcpy(g, AddressOf(&Data()->car), AddressOf(&save->garage.CarAt(row)),
                     uint32_t(sizeof(SavedCar)));  // memcpy
  } else {
    CarSetModelAndClass(g, &Data()->car, car_id);
    Car* car = At<Car>(AddressOf(Data()->car.car));
    const int16_t paint = int16_t(color);
    if (uint16_t(car->unknown_4) == 0xFFFF) {
      car->unknown_4 = paint;
    }
    const uint16_t old = car->unknown_0;
    car->unknown_0 = uint16_t(paint);
    car->unknown_2 = old;
  }
  Data()->unknown_8 = 0;
  Data()->stand_on = 0;
  QueueMessage(dispatcher, CarPickMessage::kPicked);
}

// Page 4 (sub_82270370): the car list.
void CarListPage(Guest& g) {
  ScreenPages* pages = Pages();
  MenuCursor* cursor = CarCursor();
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    PlayMenuSound(g, 0);
    StartTransition(pages, 8, 10, 5);
  } else if (MenuCursorPressed(g, cursor, kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(pages, 6, kNoPage, 0);
  }
  if (CarCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(pages, 7, kNoPage, 4);
  }
  UiMovie* movie = ListMovie();
  const Type12CarPickData* data = Data();
  ShowOrHide(g, movie, data->first_row != 0, 5, 3);
  ShowOrHide(g, movie, data->first_row != PickedList()->count - 4, 5, 4);
}

// The lobby's profile request asked: kinds 0 and 1 show pages 9 and 10.
void AskProfile(Guest& g, MessageDispatcher* dispatcher) {
  const uint32_t request = Data()->request;
  if (request == 0) {
    *At<u32_be>(kRequestKind) = 3;
    ShowPage(Pages(), 9);
  } else if (request == 1) {
    *At<u32_be>(kRequestKind) = 4;
    ShowPage(Pages(), 10);
  }
  QueueMessage(dispatcher, CarPickMessage::kAskProfile);
}

// Page 5 (sub_822728C0): the car's sheet: row 0 takes the car (the road
// cars go to the colors), row 1 opens the spec sheet.
void SheetPage(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees' frames.
  ScreenPages* pages = Pages();
  MenuCursor* cursor = SheetCursor();
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    const uint32_t row = uint32_t(int32_t(SheetCursor()->row));
    if (row == 0) {
      PlayMenuSound(g, 0);
      if (ListCursor()->row == 0) {
        StartTransition(Pages(), 14, kNoPage, 7);
      } else {
        AskProfile(g, dispatcher);
      }
    } else if (row == 1) {
      PlayMenuSound(g, 0);
      FillSpecSheet(g);
      QueueMessage(dispatcher, CarPickMessage::kSheet);
      ShowPage(Pages(), 6);
    }
    return;
  }
  if (MenuCursorPressed(g, SheetCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(pages, 11, 9, 4);
    return;
  }
  if (SheetCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(pages, 12, kNoPage, 5);
    return;
  }
  MenuCursorUpdate(g, CarCursor());
  if (CarCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 13, kNoPage, 5);
  }
}

// Page 6 (sub_82270680): the sheet's arrows reset under the spec sheet.
void SpecSheetPage(Guest& g) {
  UiMovie* movie = SheetMovie();
  SetNodeTexture(g, movie, 3, 4, 0);
  SetNodeTexture(g, movie, 3, 5, 1);
  for (int32_t child = 6; child < 10; child++) {
    HideNode(g, movie, 3, child);
  }
}

// Page 7 (sub_822704E8): the colors.
void ColorsPage(Guest& g, MessageDispatcher* dispatcher) {
  ScreenPages* pages = Pages();
  MenuCursor* cursor = ColorCursor();
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    PlayMenuSound(g, 0);
    AskProfile(g, dispatcher);
  } else if (MenuCursorPressed(g, ColorCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(pages, 15, kNoPage, 5);
  }
  if (ColorCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(pages, 16, kNoPage, 7);
  }
}

// Page 8 (sub_822702E8): backed out of the lists.
void BackPage(MessageDispatcher* dispatcher) {
  Type12CarPickData* data = Data();
  if (data->unknown_8 != 0) {
    data->request = 2;
    *At<u32_be>(kModesWord4) = 1;
  }
  Data()->stand_on = 0;
  QueueMessage(dispatcher, CarPickMessage::kPicked);
}

// Type12CarPick::Draw (sub_82273810)
void Draw(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 176);  // The original's, for its callees' frames.
  switch (int32_t(Pages()->page)) {
    case 0:
      ListsPage(g, dispatcher);
      break;
    case 3:
      TakeCarPage(g, dispatcher);
      break;
    case 4:
      CarListPage(g);
      break;
    case 5:
      SheetPage(g, dispatcher);
      break;
    case 6:
      SpecSheetPage(g);
      break;
    case 7:
      ColorsPage(g, dispatcher);
      break;
    case 8:
      BackPage(dispatcher);
      break;
    default:  // 1, 2, 9 and 10 draw nothing; -1 none.
      break;
  }
  if (Data()->request == 1) {
    game::AnswerSystemRequest(g);  // The profile request.
  }
}

// ---- Update's steps: (started word) -> done

bool FirstPass(u32_be* started) {
  if (*started != 0) {
    return false;
  }
  *started = 1;
  return true;
}

// Step 0 (sub_82272D08): the list page opens with the fade in.
bool OpeningStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 82, 1);
    if (!NamedActive(g, movie, 0)) {
      PlayLooped(g, movie, 0, 1);
    }
    if (!NamedActive(g, movie, 81)) {
      PlayLooped(g, movie, 81, 1);
    }
    SetTabCursorY(0);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  const bool done = Run(g, movie) == 0 && FadesDone();
  if (done) {
    GrayEmptyLists(g, movie);
  }
  return done;
}

// Step 1 (sub_82271238): back to the lists.
bool ListsBackStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    PlayLooped(g, movie, ListCursor()->row + 7);
    PlayLooped(g, movie, 76);
    *started = 1;
  }
  Run(g, movie);
  GrayEmptyLists(g, movie);
  return true;
}

// Step 2 (sub_82272EA0): the list cursor moved.
bool ListCursorStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  const int32_t row = ListCursor()->row;
  if (*started == 0) {
    FinishNamed(g, movie, ListCursor()->previous_row + 7);
    if (ListEnabled(Data(), row)) {
      PlayLooped(g, movie, ListCursor()->row + 7);
    } else {
      PlayNamed(g, movie, 31);
      FinishNamed(g, movie, 31);
      PlayNamed(g, movie, 32, 1, 1);
      FinishNamed(g, movie, 32);
    }
    SetNodeTexture(g, movie, 7, 0, uint32_t(row));
    SetNodeTexture(g, movie, 7, 1, uint32_t(row));
    FinishNamed(g, movie, 77);
    PlayNamed(g, movie, 77, 1);
    FinishNamed(g, movie, 17);
    FinishNamed(g, movie, 18);
    const MenuCursor* cursor = ListCursor();
    if (cursor->previous_row == 0 && cursor->row == 2) {
      SetListCursorY(80);
    } else if (cursor->previous_row == 2 && cursor->row == 0) {
      SetListCursorY(0);
    } else if (cursor->moved == -1) {
      PlayNamed(g, movie, 17, 1);
    } else if (cursor->moved == 1) {
      PlayNamed(g, movie, 18, 1);
    }
    const uint32_t text =
        ListEnabled(Data(), row) ? 931 + uint32_t(int32_t(ListCursor()->row)) : 585;
    SetScrollingText(g, movie, 2, 0, text);
    *started = 1;
  }
  Run(g, movie);
  GrayEmptyLists(g, movie);
  return true;
}

UiMovie* ShownMovie() { return FindMovie(Data()->movie == 0 ? kListMovie : kSheetMovie); }

// Steps 3 and 8 (sub_82271348, sub_82271940): the fade out (step 3 on the
// movie shown, step 8 on movie 33).
bool FadeOutStep(Guest& g, u32_be* started, UiMovie* movie) {
  if (FirstPass(started)) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  }
  Run(g, movie);
  return FadesDone();
}

// Step 5 (sub_82271420): the car list opens.
bool OpenCarListStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    Data()->cursor_row = 0;
    Data()->first_row = 0;
    ShowCarRows(g);
    for (int32_t named = 64; named < 68; named++) {
      FinishNamed(g, movie, named);
    }
    PlayNamed(g, movie, 83, 1);
    if (PickedList()->count >= 4) {
      ShowNode(g, movie, 6, 1);
      FinishNamed(g, movie, 74);
      PlayLooped(g, movie, 74, 1);
    } else {
      HideNode(g, movie, 6, 1);
    }
    const uint32_t first = Data()->first_row;
    if (first == 0) {
      HideNode(g, movie, 5, 3);
    } else if (first == PickedList()->count - 4) {
      HideNode(g, movie, 5, 4);
    } else {
      ShowNode(g, movie, 5, 3);
      ShowNode(g, movie, 5, 4);
    }
    ShowCarName(g, movie, 2);
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (done) {
    PlayLooped(g, movie, int32_t(Data()->cursor_row) + 64, 1);
  }
  return done;
}

// Step 6 (sub_82271610): the car list closes.
bool CloseCarListStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 84, 1);
    SetScrollingText(g, movie, 2, 0, 931 + uint32_t(int32_t(ListCursor()->row)));
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// The car cursor's move on the screen: wrapped to either end, or a row up
// or down (scrolling the list past the screen's four). Returns the named
// animation of a scroll (69 down, 70 up), 0 for none.
int32_t MoveCarCursor(bool scroll_animations) {
  Type12CarPickData* data = Data();
  const MenuCursor* cursor = CarCursor();
  const int32_t last = int32_t(PickedList()->count - 1);
  const int32_t previous = cursor->previous_row;
  const int32_t row = cursor->row;
  const int32_t moved = cursor->moved;
  if (previous == last && row == 0) {
    data->cursor_row = 0;
    data->first_row = 0;
    return 0;
  }
  if (previous == 0 && row == last) {
    data->cursor_row = uint32_t(last > 3 ? 3 : last);
    data->first_row = uint32_t(last - 3 >= 0 ? last - 3 : 0);
    return 0;
  }
  if (scroll_animations) {
    if (moved == -1) {
      data->cursor_row = data->cursor_row - 1;
    } else if (moved == 1) {
      data->cursor_row = data->cursor_row + 1;
    }
    const int32_t on_screen = int32_t(uint32_t(data->cursor_row));
    const int32_t bottom = last > 3 ? 3 : last;
    if (on_screen < 0) {
      data->first_row = data->first_row - 1;
      data->cursor_row = 0;
      return 70;
    }
    if (on_screen > bottom) {
      data->first_row = data->first_row + 1;
      data->cursor_row = uint32_t(bottom);
      return 69;
    }
    return 0;
  }
  if (moved == -1) {
    data->cursor_row = data->cursor_row - 1;
    if (int32_t(uint32_t(Data()->cursor_row)) < 0) {
      Data()->first_row = Data()->first_row - 1;
      Data()->cursor_row = 0;
    }
  } else if (moved == 1) {
    data->cursor_row = data->cursor_row + 1;
    if (int32_t(uint32_t(Data()->cursor_row)) > 3) {
      Data()->first_row = Data()->first_row + 1;
      Data()->cursor_row = 3;
    }
  }
  return 0;
}

// Step 7 (sub_822716E8): the car cursor moved on the list.
bool CarCursorStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    for (int32_t named = 64; named < 68; named++) {
      FinishNamed(g, movie, named);
    }
    FinishNamed(g, movie, 69);
    FinishNamed(g, movie, 70);
    const int32_t scroll = MoveCarCursor(true);
    if (scroll != 0) {
      PlayNamed(g, movie, scroll);
      SetSpareRow(g);
    }
    ShowCarRows(g);
    PlayLooped(g, movie, int32_t(Data()->cursor_row) + 64);
    ShowCarName(g, movie, 2);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 9 (sub_822719F0): the fade in on the car's name.
bool FadeInStep(Guest& g, u32_be* started) {
  UiMovie* movie = ListMovie();
  if (*started == 0) {
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    ShowCarName(g, movie, 2);
    *started = 1;
  }
  Run(g, movie);
  return FadesDone();
}

// Step 10 (sub_82273150): the sheet opens (movie 34) with the fade in.
bool OpenSheetStep(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, for its callees' frames.
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    SetUpSheet(g);
    for (int32_t named = 7; named < 17; named++) {
      FinishNamed(g, movie, named);
    }
    if (!NamedActive(g, movie, 0)) {
      PlayLooped(g, movie, 0, 1);
    }
    ResetCursor(SheetCursor(), 1, 1);
    SetSheetTabY(0);
    Data()->movie = 1;
    PlayNamed(g, movie, 112);
    PlayLooped(g, movie, SheetCursor()->row + 7);
    FinishNamed(g, movie, 49);
    FinishNamed(g, movie, 50);
    MenuCursor* cars = CarCursor();
    cars->up_down_locked = 1;
    cars->left_right_step_rows = 0;
    cars->shoulders_step_rows = 1;
    ShowOrHide(g, movie, PickedList()->count > 1, -1, 0);
    ShowCarName(g, movie, 4);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  const bool done = Run(g, movie) == 0 && FadesDone();
  if (done && PickedList()->count > 1) {
    PlayLooped(g, movie, 49, 1);
    PlayLooped(g, movie, 50, 1);
  }
  return done;
}

// Step 11 (sub_82271B80): the sheet closes back to the car list.
bool CloseSheetStep(Guest& g, u32_be* started) {
  if (FirstPass(started)) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  }
  Run(g, SheetMovie());
  const bool done = FadesDone();
  if (done) {
    UiMovie* movie = ListMovie();
    Data()->movie = 0;
    MenuCursor* cars = CarCursor();
    cars->up_down_locked = 0;
    cars->left_right_step_rows = 0;
    cars->shoulders_step_rows = 0;
    for (int32_t named = 64; named < 68; named++) {
      FinishNamed(g, movie, named);
    }
    PlayLooped(g, movie, int32_t(Data()->cursor_row) + 64);
    Data()->stand_on = 0;
  }
  return done;
}

// Step 12 (sub_82273400): the sheet's cursor moved.
bool SheetCursorStep(Guest& g, u32_be* started) {
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    const int32_t row = SheetCursor()->row;
    const int32_t previous = SheetCursor()->previous_row;
    FinishNamed(g, movie, 17);
    FinishNamed(g, movie, 18);
    FinishNamed(g, movie, previous + 7);
    PlayLooped(g, movie, row + 7);
    const int32_t moved = SheetCursor()->moved;
    if (moved == -1) {
      if (previous == 0 && row == 1) {
        SetSheetCursorY(40);
      } else {
        PlayNamed(g, movie, 17);
      }
    } else if (moved == 1) {
      if (row == 0 && previous == 1) {
        SetSheetCursorY(0);
      } else {
        PlayNamed(g, movie, 18);
      }
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 13 (sub_82271CA0): another car picked on the sheet.
bool SheetCarStep(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, for its callees' frames.
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    MoveCarCursor(false);
    ShowCarRows(g);
    FillSheet(g);
    ShowColors(g);
    Data()->model_made = 0;
    ResetCursor(ColorCursor(), int32_t(Data()->paint_count - 1), 1);
    ShowCarName(g, movie, 4);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

uint32_t ColorAnimation(uint32_t table, uint32_t index) {
  return *Element<u32_be>(table, index);
}

// The colors' swatch animations replayed, the cursor's on the color.
void ReplaySwatches(Guest& g, UiMovie* movie) {
  for (uint32_t i = 0; i < 9; i++) {
    FinishNamed(g, movie, int32_t(ColorAnimation(kColorCursorAnimations, i)));
    PlayNamed(g, movie, int32_t(ColorAnimation(kColorSwatchAnimations, i)));
    FinishNamed(g, movie, int32_t(ColorAnimation(kColorSwatchAnimations, i)));
  }
}

// Step 14 (sub_82273520): the colors open.
bool OpenColorsStep(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, for its callees' frames.
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 113);
    SetScrollingText(g, movie, 4, 0, 934 + uint32_t(int32_t(ListCursor()->row)));
    ReplaySwatches(g, movie);
    MenuCursor* cursor = ColorCursor();
    cursor->previous_row = int32_t(cursor->row);
    cursor->row = 0;
    const int32_t row = ColorCursor()->row;
    SetColorCursorY(uint32_t(row) << 5);
    PlayLooped(g, movie, int32_t(ColorAnimation(kColorCursorAnimations, uint32_t(row))));
    ShowStandColor(g, row);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Step 15 (sub_82271EB0): the colors close.
bool CloseColorsStep(Guest& g, u32_be* started) {
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    for (uint32_t i = 0; i < 9; i++) {
      FinishNamed(g, movie, int32_t(ColorAnimation(kColorCursorAnimations, i)));
    }
    PlayNamed(g, movie, 114);
    ShowCarName(g, movie, 4);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Step 16 (sub_82273688): the color cursor moved.
bool ColorCursorStep(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 160);  // The original's, for its callees' frames.
  UiMovie* movie = SheetMovie();
  if (*started == 0) {
    const uint32_t last = Data()->paint_count - 1;
    const uint32_t row = uint32_t(int32_t(ColorCursor()->row));
    const uint32_t previous = uint32_t(int32_t(ColorCursor()->previous_row));
    FinishNamed(g, movie, 106);
    FinishNamed(g, movie, 107);
    ReplaySwatches(g, movie);
    PlayLooped(g, movie, int32_t(ColorAnimation(kColorCursorAnimations, row)));
    if (last == previous && row == 0) {
      SetColorCursorY(0);
    } else if (last == row && previous == 0) {
      SetColorCursorY(row << 5);
    } else if (ColorCursor()->moved == -1) {
      PlayNamed(g, movie, 106);
    } else if (ColorCursor()->moved == 1) {
      PlayNamed(g, movie, 107);
    }
    ShowStandColor(g, ColorCursor()->row);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 17 (sub_822720C0): movie 34's animation to its end.
bool SheetWaitStep(Guest& g, u32_be* started) {
  UiMovie* movie = SheetMovie();
  FirstPass(started);
  return Run(g, movie) == 0;
}

// Type12CarPick::Update (sub_822738F8): the running step to its end (none:
// the shown movie runs, except on page 3), then the stand.
void Update(Guest& g) {
  guest::StackFrame frame(g.ctx, 272);  // The original's, for its callees' frames.
  UiMovie* shown = ShownMovie();
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    if (pages->page != 3) {
      Run(g, shown);
    }
  } else {
    bool done = true;  // A negative step ends at once.
    u32_be* started = &pages->unknown_24;
    switch (step < 0 ? -1 : step) {
      case -1:
        break;
      case 0:
        done = OpeningStep(g, started);
        break;
      case 1:
        done = ListsBackStep(g, started);
        break;
      case 2:
        done = ListCursorStep(g, started);
        break;
      case 3:
        done = FadeOutStep(g, started, shown);
        break;
      case 4:  // Done at once (sub_82432A68).
        break;
      case 5:
        done = OpenCarListStep(g, started);
        break;
      case 6:
        done = CloseCarListStep(g, started);
        break;
      case 7:
        done = CarCursorStep(g, started);
        break;
      case 8:
        done = FadeOutStep(g, started, ListMovie());
        break;
      case 9:
        done = FadeInStep(g, started);
        break;
      case 10:
        done = OpenSheetStep(g, started);
        break;
      case 11:
        done = CloseSheetStep(g, started);
        break;
      case 12:
        done = SheetCursorStep(g, started);
        break;
      case 13:
        done = SheetCarStep(g, started);
        break;
      case 14:
        done = OpenColorsStep(g, started);
        break;
      case 15:
        done = CloseColorsStep(g, started);
        break;
      case 16:
        done = ColorCursorStep(g, started);
        break;
      case 17:
        done = SheetWaitStep(g, started);
        break;
      default:  // Past the table (the game starts no others).
        done = false;
        break;
    }
    if (done) {
      FinishTransition(Pages());
    }
  }
  UpdateStand(g);
}

// ---- The machine's other handlers

// Message 36 (sub_8226FB20): back to the sheet's page.
void BackToSheet(Guest& g) {
  UiMovie* movie = SheetMovie();
  SetNodeTexture(g, movie, 3, 4, 0);
  SetNodeTexture(g, movie, 3, 5, 0);
  SetNodeTexture(g, movie, 3, 6, 1);
  SetNodeTexture(g, movie, 3, 7, 1);
  ShowNode(g, movie, 3, 6);
  ShowNode(g, movie, 3, 7);
  HideNode(g, movie, 3, 8);
  HideNode(g, movie, 3, 9);
  ShowPage(Pages(), 5);
}

// Options word 5 as the profile request set it.
void StoreProfileWord() { SaveDataOf(0)->options.unknown_0[5] = Data()->unknown_2796; }

// Message 39 (sub_8226EFE0): the request answered yes.
void RequestYes() {
  if (Pages()->page == 9) {
    Data()->unknown_2796 = 1;
    StoreProfileWord();
  }
  Data()->unknown_2812 = 1;
  Data()->next_page = 3;
  Data()->next_step = 3;
  Data()->movie = 1;
}

// The page the request's other answers return to: the colors for the road
// cars, else the sheet.
void QueueReturn() {
  Data()->next_page = ListCursor()->row == 0 ? 7 : 5;
  Data()->next_step = -1;
}

// Message 40 (sub_8226F070): the request answered no.
void RequestNo() {
  const int32_t page = Pages()->page;
  if (page == 9) {
    Data()->unknown_2796 = 0;
    Data()->next_page = 3;
    Data()->next_step = 3;
    StoreProfileWord();
  } else if (page == 10) {
    QueueReturn();
  }
}

// Message 38 (sub_8226F160): the queued page shown (through its step).
void ShowQueuedPage() {
  ScreenPages* pages = Pages();
  const int32_t page = Data()->next_page;
  const int32_t step = Data()->next_step;
  if (page != pages->page) {
    pages->unknown_8 = pages->page;
  }
  pages->pending_after = kNoPage;
  if (step == kNoPage) {
    pages->page = page;
    pages->pending = kNoPage;
  } else {
    pages->pending = step;
    pages->next = page;
    pages->page = kNoPage;
  }
  Data()->next_page = -1;
  Data()->next_step = -1;
}

void FinishMovieIfLoaded(Guest& g, uint32_t id) {
  if (UiMovie* movie = FindMovie(id)) {
    FinishMovie(g, movie);
  }
}

// Message 21 (sub_8226FC20): suspended (the movies deleted when asked).
void Suspend(Guest& g, FrontEndScreen* screen) {
  FinishMovieIfLoaded(g, kListMovie);
  FinishMovieIfLoaded(g, kSheetMovie);
  if (screen->deletes_movie != 0) {
    DeleteMovie(g, kListMovie);
    DeleteMovie(g, kSheetMovie);
    screen->movie_loaded = 0;
  }
}

// State 8, message 3 (sub_8226FCC8): the next screen by the request's kind.
void OpenNext(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  Type12CarPickData* data = Data();
  const uint32_t request = data->request;
  if (request < 3) {
    uint32_t message;
    if (request == 0) {
      message = uint32_t(*At<u32_be>(kNetState) - 0x1000) <= 12 ? CarPickMessage::kOnline
                                                                 : CarPickMessage::kOffline;
    } else if (request == 1) {
      if (data->unknown_2812 != 0) {
        *At<u32_be>(kOnlineCarFromGarage) = ListCursor()->row == kGarageList ? 1 : 0;
        renderer::Memcpy(g, kOnlineCar, AddressOf(&data->car), uint32_t(sizeof(SavedCar)));  // memcpy
        At<u32_be>(*At<u32_be>(kOnlineRecord))[54] = At<Car>(AddressOf(data->car.car))->car_id;
      }
      At<u32_be>(*At<u32_be>(kOnlineRecord))[40] = 0;
      message = CarPickMessage::kRequest;
    } else {
      message = CarPickMessage::kNotice;
    }
    QueueMessage(dispatcher, message);
  }
  screen->machine.state = CarPickState::kWaiting;
}

// Message 4 (sub_8226FDE0): the lists' entries freed, the movies deleted.
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = CarPickState::kLeaving;
  FinishMovieIfLoaded(g, kListMovie);
  FinishMovieIfLoaded(g, kSheetMovie);
  for (uint32_t i = 0; i < Type12CarPickData::kLists; i++) {
    while (Data()->lists[i].count != 0) {
      Type12CarList& list = Data()->lists[i];
      const uint32_t n = list.count - 1;
      list.count = n;
      FreePages(g, *Element<u32_be>(AddressOf(list.entries), n));
    }
  }
  DeleteMovie(g, kListMovie);
  DeleteMovie(g, kSheetMovie);
  QueueMessage(dispatcher, CarPickMessage::kLeave);
}

// State 9, messages 6 and 7 (sub_8226F948, sub_8226F918): the request kind
// set, then the screen opens.
void Reopen(FrontEndScreen* screen, uint32_t request) {
  Data()->request = request;
  screen->machine.state =
      screen->movie_loaded != 0 ? CarPickState::kShow : CarPickState::kOpenMovie;
}

}  // namespace

// Color::HsvToRgb (sub_8226F9D8)
void HsvToRgb(float rgb[4], const float hsv[3]) {
  constexpr float kOne = 1.0f;                // [0x82000A20]
  constexpr float kPerSector = 1.0f / 60.0f;  // [0x820029C0]
  const float hue = hsv[0];
  const float saturation = hsv[1];
  const float value = hsv[2];
  if (saturation == 0.0f) {
    rgb[0] = value;
    rgb[1] = value;
    rgb[2] = value;
    return;
  }
  const float sectors = hue * kPerSector;
  const float low = (kOne - saturation) * value;
  const int32_t whole = TruncateToInt32(double(sectors));
  const int32_t sector = whole % 6;
  const float fraction = sectors - float(double(int64_t(sector)));
  const float rest = kOne - fraction;
  const float falling =
      float(-std::fma(double(saturation), double(fraction), -double(kOne))) * value;
  const float rising = float(-std::fma(double(rest), double(saturation), -double(kOne))) * value;
  switch (uint32_t(sector)) {
    case 0:
      rgb[0] = value;
      rgb[1] = rising;
      rgb[2] = low;
      break;
    case 1:
      rgb[0] = falling;
      rgb[1] = value;
      rgb[2] = low;
      break;
    case 2:
      rgb[0] = low;
      rgb[1] = value;
      rgb[2] = rising;
      break;
    case 3:
      rgb[0] = low;
      rgb[1] = falling;
      rgb[2] = value;
      break;
    case 4:
      rgb[0] = rising;
      rgb[1] = low;
      rgb[2] = value;
      break;
    case 5:
      rgb[0] = value;
      rgb[1] = low;
      rgb[2] = falling;
      break;
    default:  // A negative hue: nothing written.
      return;
  }
  rgb[3] = kOne;
}

void InitType12CarPick(Guest& g, FrontEndScreen* screen) {
  constexpr Transition kTransitions[] = {
      {0, 1, 0x8226F560, 0},   // Create
      {1, 1, 0x8226F1C8, 2},   // OpenMovie
      {2, 1, 0x8226F850, 0},   // WaitForMovie
      {4, 1, 0x82272840, 5},   // Show
      {5, 1, 0x82273810, 0},   // Draw
      {5, 0, 0x822738F8, 0},   // Update
      {5, 36, 0x8226FB20, 0},  // BackToSheet
      {5, 39, 0x8226EFE0, 0},  // RequestYes
      {5, 40, 0x8226F070, 0},  // RequestNo
      {5, 41, 0x8226F128, 0},  // QueueReturn
      {5, 38, 0x8226F160, 0},  // ShowQueuedPage
      {5, 21, 0x8226FC20, 8},  // Suspend
      {8, 3, 0x8226FCC8, 0},   // OpenNext
      {9, 6, 0x8226F948, 0},   // Reopen (request 0)
      {9, 7, 0x8226F918, 0},   // Reopen (request 1)
      {5, 4, 0x8226FDE0, 0},   // Leave
      {9, 4, 0x8226FDE0, 0},
      {10, 4, 0x8226FDE0, 0},
      {7, 4, 0x8226F768, 6},  // Destroy
  };
  constexpr FunctorSlots kSlots[] = {
      {676, 708}, {644, 1252}, {196, 804}, {452, 1060}, {260, 868}, {580, 1188}, {324, 932},
      {516, 1124}, {388, 996}, {132, 740}, {164, 772}, {228, 836}, {292, 900}, {356, 964},
      {420, 1028}, {484, 1092}, {548, 1156}, {612, 1220}, {100, 1284}};
  AddTransitionsOnFrame(g, screen, kTransitions, kSlots, 1360);
}

}  // namespace game

using namespace game;

#define SBX_TYPE12_CAR_PICK_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                   \
  Guest g(ctx, base);                      \
  (void)g;

namespace {
FrontEndScreen* ScreenAt(uint32_t address) { return At<FrontEndScreen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
using StepFunction = bool (*)(Guest&, u32_be*);
void RunStep(PPCContext& ctx, Guest& g, StepFunction step) {
  ctx.r3.u64 = step(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}
}  // namespace

// ---- The car pick's handlers: r3 the screen, r4 the dispatcher.

extern "C" GUEST_FUNC(sub_8226F560) {  // Create
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F560)
  Create(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226F4E8) {  // ResetData: r3 the data.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F4E8)
  ResetData(g, At<Type12CarPickData>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226F768) {  // Destroy
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F768)
  Destroy(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226F1C8) {  // OpenMovie
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F1C8)
  OpenMovies(g);
}

extern "C" GUEST_FUNC(sub_8226F850) {  // WaitForMovie
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F850)
  WaitForMovies(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82272840) {  // Show
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272840)
  Show(g);
}

extern "C" GUEST_FUNC(sub_82273810) {  // Draw
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273810)
  Draw(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822738F8) {  // Update
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822738F8)
  Update(g);
}

extern "C" GUEST_FUNC(sub_8226FB20) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226FB20)
  BackToSheet(g);
}

extern "C" GUEST_FUNC(sub_8226EFE0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226EFE0)
  RequestYes();
}

extern "C" GUEST_FUNC(sub_8226F070) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F070)
  RequestNo();
}

extern "C" GUEST_FUNC(sub_8226F128) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F128)
  QueueReturn();
}

extern "C" GUEST_FUNC(sub_8226F160) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F160)
  ShowQueuedPage();
}

extern "C" GUEST_FUNC(sub_8226FC20) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226FC20)
  Suspend(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226FCC8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226FCC8)
  OpenNext(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8226F948) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F948)
  Reopen(ScreenAt(ctx.r3.u32), 0);
}

extern "C" GUEST_FUNC(sub_8226F918) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F918)
  Reopen(ScreenAt(ctx.r3.u32), 1);
}

extern "C" GUEST_FUNC(sub_8226FDE0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226FDE0)
  Leave(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82273AD8) {  // InitStates
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273AD8)
  InitType12CarPick(g, ScreenAt(ctx.r3.u32));
}

// ---- Draw's pages: r3 the dispatcher, r4 the screen.

extern "C" GUEST_FUNC(sub_8226FF68) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226FF68)
  ListsPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82270180) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270180)
  TakeCarPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82270370) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270370)
  CarListPage(g);
}

extern "C" GUEST_FUNC(sub_822728C0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822728C0)
  SheetPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82270680) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270680)
  SpecSheetPage(g);
}

extern "C" GUEST_FUNC(sub_822704E8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822704E8)
  ColorsPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822702E8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822702E8)
  BackPage(DispatcherAt(ctx.r3.u32));
}

// ---- Update's steps: r3 the started word, r3 out done.

extern "C" GUEST_FUNC(sub_82272D08) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272D08)
  RunStep(ctx, g, OpeningStep);
}

extern "C" GUEST_FUNC(sub_82271238) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271238)
  RunStep(ctx, g, ListsBackStep);
}

extern "C" GUEST_FUNC(sub_82272EA0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272EA0)
  RunStep(ctx, g, ListCursorStep);
}

extern "C" GUEST_FUNC(sub_82271348) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271348)
  ctx.r3.u64 = FadeOutStep(g, At<u32_be>(ctx.r3.u32), ShownMovie()) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82271420) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271420)
  RunStep(ctx, g, OpenCarListStep);
}

extern "C" GUEST_FUNC(sub_82271610) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271610)
  RunStep(ctx, g, CloseCarListStep);
}

extern "C" GUEST_FUNC(sub_822716E8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822716E8)
  RunStep(ctx, g, CarCursorStep);
}

extern "C" GUEST_FUNC(sub_82271940) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271940)
  ctx.r3.u64 = FadeOutStep(g, At<u32_be>(ctx.r3.u32), ListMovie()) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822719F0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822719F0)
  RunStep(ctx, g, FadeInStep);
}

extern "C" GUEST_FUNC(sub_82273150) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273150)
  RunStep(ctx, g, OpenSheetStep);
}

extern "C" GUEST_FUNC(sub_82271B80) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271B80)
  RunStep(ctx, g, CloseSheetStep);
}

extern "C" GUEST_FUNC(sub_82273400) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273400)
  RunStep(ctx, g, SheetCursorStep);
}

extern "C" GUEST_FUNC(sub_82271CA0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271CA0)
  RunStep(ctx, g, SheetCarStep);
}

extern "C" GUEST_FUNC(sub_82273520) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273520)
  RunStep(ctx, g, OpenColorsStep);
}

extern "C" GUEST_FUNC(sub_82271EB0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271EB0)
  RunStep(ctx, g, CloseColorsStep);
}

extern "C" GUEST_FUNC(sub_82273688) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82273688)
  RunStep(ctx, g, ColorCursorStep);
}

extern "C" GUEST_FUNC(sub_822720C0) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822720C0)
  RunStep(ctx, g, SheetWaitStep);
}

// ---- Helpers the steps share.

extern "C" GUEST_FUNC(sub_82272370) {  // BuildLists
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272370)
  BuildLists(g);
}

extern "C" GUEST_FUNC(sub_82270728) {  // SetUpListPage
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270728)
  SetUpListPage(g);
}

extern "C" GUEST_FUNC(sub_82270A18) {  // ShowCarRows
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270A18)
  ShowCarRows(g);
}

extern "C" GUEST_FUNC(sub_82271088) {  // SetSpareRow
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271088)
  SetSpareRow(g);
}

extern "C" GUEST_FUNC(sub_822711B8) {  // r3 the row.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822711B8)
  SetTabCursorY(ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_82271B00) {  // r3 the row.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271B00)
  SetSheetTabY(ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_82272218) {  // r3 the y.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272218)
  SetListCursorY(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82272288) {  // r3 the y.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272288)
  SetSheetCursorY(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_822722F8) {  // r3 the y.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822722F8)
  SetColorCursorY(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82270BA8) {  // FillSheet
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270BA8)
  FillSheet(g);
}

extern "C" GUEST_FUNC(sub_82270E68) {  // ShowColors
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82270E68)
  ShowColors(g);
}

extern "C" GUEST_FUNC(sub_82272BA0) {  // SetUpSheet
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272BA0)
  SetUpSheet(g);
}

extern "C" GUEST_FUNC(sub_82271FA8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82271FA8)
  ShowStandCarAnimation(g);
}

extern "C" GUEST_FUNC(sub_82272040) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272040)
  HideStandCarAnimation(g);
}

extern "C" GUEST_FUNC(sub_822725B8) {  // ShowStandColor: r3 the color.
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_822725B8)
  ShowStandColor(g, ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_82272668) {  // UpdateStand
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272668)
  UpdateStand(g);
}

extern "C" GUEST_FUNC(sub_82272128) {  // FillSpecSheet
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_82272128)
  FillSpecSheet(g);
}

// The sheet's figures: r3 the spec sheet's figures (its +16), r4 the entry
// or the garage car.
extern "C" GUEST_FUNC(sub_8226F200) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F200)
  SheetFromEntry(At<SpecSheetData>(ctx.r3.u32 - 16), At<Type12CarEntry>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8226F308) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F308)
  SheetFromGarageCar(g, At<SpecSheetData>(ctx.r3.u32 - 16), At<SavedCar>(ctx.r4.u32));
}

// r3 the sheet's car data, r4 the entry.
extern "C" GUEST_FUNC(sub_8226F978) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F978)
  SheetCarData(g, ctx.r3.u32, At<Type12CarEntry>(ctx.r4.u32));
}

// HSV to RGB on the game's four and three floats.
void game::HsvToRgbColor(Guest& g, f32_be* out, const f32_be* in) {
  const float hsv[3] = {in[0], in[1], in[2]};
  float rgb[4] = {out[0], out[1], out[2], out[3]};
  HsvToRgb(rgb, hsv);
  for (int i = 0; i < 4; i++) {
    out[i] = rgb[i];
  }
  g.ctx.fpscr.disableFlushMode();
}

// r3 the RGB out, r4 the HSV.
extern "C" GUEST_FUNC(sub_8226F9D8) {
  SBX_TYPE12_CAR_PICK_FALLBACK(sub_8226F9D8)
  game::HsvToRgbColor(g, At<f32_be>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}
