// The tuning shop screen's machine (--native_tuning_screen): its creation, movies,
// start, the dialog's answers, its leave, close and teardown.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/tuning_screen.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"

#include <bit>
#include <cmath>

SBX_SETTING_DECLARE(bool, native_tuning_screen);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_tuning_screen); }

// The machine's states.
constexpr uint32_t kOpenMovies = 1;
constexpr uint32_t kWaitForMovies = 2;
constexpr uint32_t kReady = 4;
constexpr uint32_t kRunning = 5;
constexpr uint32_t kDone = 6;
constexpr uint32_t kClosing = 7;
constexpr uint32_t kUnloading = 8;
constexpr uint32_t kDormant = 9;  // Waits for message 12.

// The machine's messages.
constexpr uint32_t kUpdateMessage = 0;
constexpr uint32_t kDrawMessage = 1;
constexpr uint32_t kUnloadedMessage = 3;
constexpr uint32_t kCloseMessage = 4;
constexpr uint32_t kLeaveMessage = 11;
constexpr uint32_t kOpenMessage = 12;
constexpr uint32_t kDialogYes = 38;
constexpr uint32_t kDialogNo = 39;
constexpr uint32_t kNoticeClosed = 40;
constexpr uint32_t kDialogBack = 41;
constexpr uint32_t kDialogClosed = 42;
constexpr uint32_t kEquipAsked = 34;  // Posted when the equip question closes.

// The movies' file ids.
constexpr uint32_t kTuningMovieFile = 22546;
constexpr uint32_t kVinylMovieFile = 22547;
constexpr uint32_t kStickerMovieFile = 22548;

constexpr uint32_t kMemRelease = 0x8000;

constexpr int32_t kNone = -1;

// The busy icon's named animations in the shop's movie.
constexpr uint32_t kBusyLoop = 172;
constexpr uint32_t kBusyShow = 171;
constexpr uint32_t kBusyHide = 173;

constexpr int32_t kFullMoney = 9999999;  // Start's, before the save's money is read.
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr float kZero = 0.0f;  // 0x82000A24
constexpr float kOne = 1.0f;   // 0x82000A20
constexpr float kWheelsPerAxle = 2.0f;                                // 0x820021A8
constexpr float kNewtonMetersToKgfM = std::bit_cast<float>(0x3DD0FAC6u);  // 0x8200ACC0

// TuningMachine::ZeroRecord16 (sub_821FC680)
void ResetLayout(TuningLayout* layout) {
  layout->size_scale = kZero;
  layout->x = 0;
  layout->position_scale = kZero;
  layout->y = 0;
}

void ResetDecal(TuningDecal* decal) {
  decal->x = 0;
  decal->y = 0;
  decal->angle = kZero;
  decal->scale = kOne;
  decal->flip = 0;
  decal->unknown_20 = 0;
}


// The history popped until `state` comes up (the original loops until it does).
int32_t PopHistoryTo(TuningScreen* screen, int32_t state) {
  int32_t popped;
  do {
    screen->history_depth = uint8_t(screen->history_depth - 1);
    popped = *guest::Element<i32_be>(AddressOf(screen->history), screen->history_depth);
    screen->state = popped;
  } while (popped != state);
  return popped;
}

// The category menu reset to the page's rows and cursor (TuningScreen::PageItemCount and
// PageCursor, native in tuning_pages.cpp but not declared).
void ResetCategoryMenu(Guest& g, TuningScreen* screen) {
  const int32_t count = uint8_t(g.Call(sub_821CB2E8, screen));  // TuningScreen::PageItemCount
  const int32_t cursor = uint8_t(g.Call(sub_821CB270, screen));  // TuningScreen::PageCursor
  MenuCursor* menu = screen->category_menu;
  menu->first_row = 0;
  menu->last_row = count - 1;
  menu->wraps = 1;
  menu->moved = 0;
  menu->row = cursor;
  menu->previous_row = cursor;
  menu->unknown_44 = 0;
  menu->unknown_56 = 0;
  menu->unknown_60 = 8;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
}

}  // namespace

SavedCar& TuningGarageCar(const TuningScreen* screen) { return screen->save->garage.Selected(); }

// The car data rebuilt from the garage car, a power curve made from its engine on the
// caller's frame, and the numbers the menu shows.
void ComputeCarStats(Guest& g, TuningScreen* screen, PowerCurve* curve) {
  g.Call(sub_821DD738, screen);  // TuningScreen::SetUpCarData
  CarData& car = screen->car_data;
  g.Call(sub_820CE598, curve, &car.drivetrain[0]);  // PowerCurve::FromEngine
  PowerCurveShift(g, curve, 0);
  screen->shown_displacement = base::TruncateToInt32(float(car.drivetrain[5]));
  screen->shown_torque = float(curve->peak_torque) * kNewtonMetersToKgfM;
  const float wheels = float(car.axles[1].wheel_mass) + float(car.axles[0].wheel_mass);
  screen->shown_weight = base::TruncateToInt32(float(std::fma(double(wheels), double(kWheelsPerAxle),
                                                          double(float(car.mass)))));
  screen->shown_power = base::TruncateToInt32(float(curve->most_power));
}


// TuningMachine::Init: the machine's transitions, each a member functor of the screen.
void InitTuningMachine(Guest& g, TuningScreen* screen) {
  static constexpr Transition kTransitions[] = {
      {0, kDrawMessage, 0x821CCA00, 0},                     // Create
      {kOpenMovies, kDrawMessage, 0x821CA2E8, kWaitForMovies},  // OpenMovies
      {kWaitForMovies, kDrawMessage, 0x821CCF20, 0},        // WaitForMovies
      {kReady, kDrawMessage, 0x821E5728, kRunning},         // Start
      {kRunning, kDrawMessage, 0x821E4D10, 0},              // TuningScreen::HandleInput
      {kRunning, kUpdateMessage, 0x821E5010, 0},            // TuningScreen::Update
      {kRunning, kDialogYes, 0x821E0A60, 0},                // TuningScreen::OnDialogYes
      {kRunning, kDialogNo, 0x821CCFC0, 0},                 // OnDialogNo
      {kRunning, kDialogBack, 0x821CCFC0, 0},               // OnDialogNo
      {kRunning, kNoticeClosed, 0x821CDDF0, 0},             // OnNoticeClosed
      {kRunning, kDialogClosed, 0x821D6CD8, 0},             // OnDialogClosed
      {kRunning, kLeaveMessage, 0x821D4E38, kUnloading},    // Unload
      {kUnloading, kUnloadedMessage, 0x8219A7C8, 0},        // Screen::LeaveToHub
      {kDormant, kOpenMessage, 0x821BA140, 0},              // ScreenMachine::Reenter
      {kRunning, kCloseMessage, 0x821D4EB8, 0},             // Close
      {kDormant, kCloseMessage, 0x821D4EB8, 0},             // Close
      {kClosing, kCloseMessage, 0x821CA280, kDone},         // Destroy
  };
  static constexpr FunctorSlots kSlots[] = {
      {612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996},
      {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836},
      {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156},
  };
  static_assert(std::size(kTransitions) == std::size(kSlots));
  AddTransitionsOnFrame(g, &screen->machine, AddressOf(screen), kTransitions, kSlots,
                        std::size(kTransitions), 1232);
}

// TuningMachine::Create: the screen's state reset, its command queue and two menus made,
// then open the movies (or wait for message 12).
void CreateTuningScreen(Guest& g, TuningScreen* screen) {
  screen->movies_loaded = 0;
  screen->state = 0;
  screen->category = 0;
  screen->item = 0;
  screen->level = 0;
  screen->type = 0;
  screen->bonnet_choice = 0;
  screen->option = 0;
  screen->dialog_cursor = 0;
  for (uint8_t& byte : screen->unknown_9666) {
    byte = 0;
  }
  screen->item_count = 0;
  screen->level_count = 0;
  screen->type_count = 0;
  screen->row_count = 0;
  screen->option_count = 0;
  screen->history_depth = 0;
  screen->refresh = 1;
  screen->unknown_9712 = 0;
  screen->pages_enabled = 1;
  screen->unknown_9684 = 17;
  for (i32_be& word : screen->unknown_9688) {
    word = kNone;
  }
  for (u32_be& word : screen->unknown_9740) {
    word = 0;
  }
  screen->stand_action = kNone;
  screen->busy_icon[0] = 0;
  for (int i = 1; i < 5; i++) {
    screen->busy_icon[i] = uint32_t(kNone);
  }
  screen->pages = nullptr;
  screen->category_menu = nullptr;
  screen->wheel_part = 0;
  screen->unknown_25200 = 0;
  screen->wheel_brand = 0;
  screen->unknown_25208 = 0;
  screen->brand_list_offset = 0;
  screen->unknown_25216 = 0;
  screen->wheel_model = 0;
  screen->wheel_last_model = 0;
  screen->picked_inch_up = 0;
  for (u32_be& word : screen->unknown_25232) {
    word = 0;
  }
  screen->second_wheels_step = 0;
  screen->paint_row = 0;
  screen->picked_hue = 0;
  screen->picked_saturation = 0;
  screen->picked_value = 0;
  screen->picked_paint_type = 0;
  for (u32_be& word : screen->unknown_30460) {
    word = 0;
  }
  screen->light_kit_group = 0;
  screen->unknown_30496 = 0;
  screen->light_kit_kind = 0;
  screen->unknown_30504 = 0;
  screen->light_kit_a_row = 0;
  for (i32_be& word : screen->light_kit_a) {
    word = 0;
  }
  for (u32_be& word : screen->unknown_30528) {
    word = 0;
  }
  screen->light_kit_b_row = 0;
  for (i32_be& word : screen->light_kit_b) {
    word = 0;
  }
  for (u32_be& word : screen->unknown_30560) {
    word = 0;
  }
  screen->editor_page = 0;
  screen->unknown_30728 = 0;
  screen->editor_slot = 0;
  screen->unknown_30736 = 0;
  screen->editor_operation = 0;
  screen->unknown_30744 = 0;
  screen->edit_row = 0;
  screen->unknown_30752 = 0;
  screen->order_slot = 0;
  screen->picked_image = 0;
  screen->image_group = 0;
  for (u32_be& word : screen->unknown_30772) {
    word = 0;
  }
  screen->sticker_dialog_row = 0;
  screen->editor_last_page = 0;
  screen->editor_last_layer = 0;
  screen->unknown_30792 = 0;
  screen->unknown_9672 = 0;

  // The vinyl layers' and stickers' ids count 0 to 2 (and 0 to 4) on each page (area).
  for (int i = 0; i < TuningScreen::kVinyls; i++) {
    screen->vinyl_ids[i] = i % 3;
    screen->saved_vinyl_ids[i] = i % 3;
  }
  for (int i = 0; i < 3; i++) {
    screen->layer_order[i] = i;
  }
  for (int i = 0; i < TuningScreen::kStickers; i++) {
    screen->saved_sticker_ids[i] = i % 5;
    screen->sticker_ids[i] = i % 5;
  }
  for (int i = 0; i < 5; i++) {
    screen->sticker_order[i] = i;
  }

  ResetDecal(&screen->decal);
  for (int i = 0; i < TuningScreen::kVinyls; i++) {
    ResetDecal(&screen->vinyls[i]);
    ResetDecal(&screen->saved_vinyls[i]);
  }
  for (int i = 0; i < TuningScreen::kStickers; i++) {
    ResetDecal(&screen->saved_stickers[i]);
    ResetDecal(&screen->stickers[i]);
  }
  screen->interior_3_mode = 0;
  screen->unknown_33544 = 0;
  screen->unknown_33548 = 0;
  screen->unknown_33552 = 0;
  screen->unknown_33556 = 0;
  screen->unknown_33560 = 0;
  screen->unknown_33564 = 0;
  screen->unknown_33568 = 0;
  screen->unknown_33572 = 0;
  for (u32_be& word : screen->unknown_33576) {
    word = 0;
  }
  screen->price = 0;
  screen->shown_displacement = 0;
  screen->shown_weight = 0;
  screen->shown_power = 0;
  screen->shown_torque = kZero;
  screen->unknown_36824 = 0;
  for (TuningLayout& layout : screen->layouts) {
    ResetLayout(&layout);
  }
  for (i32_be& state : screen->history) {
    state = 0;
  }

  const uint32_t pages = AllocPages(g, sizeof(ScreenPages));
  screen->pages = At<ScreenPages>(pages);
  const uint32_t category_menu = AllocPages(g, sizeof(MenuCursor));
  screen->category_menu = At<MenuCursor>(category_menu);
  const uint32_t editor_menu = AllocPages(g, sizeof(MenuCursor));
  screen->editor_menu = At<MenuCursor>(editor_menu);
  ResetDecalImages(&screen->decal_images);

  // The allocations aren't checked. The queue's pending_after and the menus' words at
  // 44, 56 and 60 are left as allocated.
  ResetCommandQueue(screen->pages, TuningState::kMainMenu);
  for (MenuCursor* menu : {screen->category_menu.get(), screen->editor_menu.get()}) {
    menu->first_row = 0;
    menu->last_row = 6;
    menu->wraps = 1;
    menu->row = 0;
    menu->previous_row = 0;
    menu->moved = 0;
    menu->wrapped = 0;
    menu->unknown_48 = 0;
    menu->unknown_52 = 0;
    menu->side = 0;
    menu->player = 0;
    menu->up_down_locked = 0;
    menu->left_right_step_rows = 0;
    menu->shoulders_step_rows = 0;
  }
  screen->machine.state = screen->waits_for_open != 0 ? kOpenMovies : kDormant;
}

// TuningMachine::OpenMovies
void OpenTuningMovies(Guest& g, TuningScreen* screen) {
  g.Call(sub_8211E9C8, kTuningMovie, kTuningMovieFile);   // UiMovies::Open
  g.Call(sub_8211E9C8, kVinylMovie, kVinylMovieFile);     // UiMovies::Open
  g.Call(sub_8211E9C8, kStickerMovie, kStickerMovieFile); // UiMovies::Open
  screen->movies_loaded = 0;
}

// TuningMachine::WaitForMovies: once the three movies are loaded, the menu is redrawn
// and the screen starts (or waits for message 12).
void WaitForTuningMovies(TuningScreen* screen) {
  if (screen->movies_loaded == 0 && MovieLoaded(kTuningMovie) && MovieLoaded(kVinylMovie) &&
      MovieLoaded(kStickerMovie)) {
    screen->movies_loaded = 1;
  }
  if (screen->movies_loaded != 0) {
    screen->refresh = 1;
    screen->machine.state = screen->waits_for_open != 0 ? kDormant : kReady;
  }
}

// DecalImages::Reset
void ResetDecalImages(DecalImages* images) {
  for (DecalImage& image : images->images) {
    image.asset = uint32_t(kNone);
    image.handle = 0;
    image.state = DecalImage::kNone;
    image.buffer = 0;
    image.size = 0;
    image.loaded = 0;
    image.requested = 0;
    image.texture_header = 0;
    image.texture_data = 0;
  }
  images->unknown_8852 = 0;
}

// A movie's texture as loaded.
uint32_t MovieTextureAt(uint32_t movie, uint32_t index) {
  const u32_be* textures = At<u32_be>(FindMovie(movie)->textures.data);
  return At<MovieTexture>(textures[index])->texture;
}

// DecalImages::SavePlaceholders14: the sticker editor's placeholder textures.
void SaveStickerPlaceholders(DecalImages* images) {
  images->sticker_placeholders[0] = MovieTextureAt(kStickerMovie, 160);
  images->sticker_placeholders[1] = MovieTextureAt(kStickerMovie, 159);
}

// DecalImages::SavePlaceholders: the editors' placeholder textures, as loaded.
void SaveDecalPlaceholders(DecalImages* images) {
  images->vinyl_placeholders[0] = MovieTextureAt(kVinylMovie, 181);
  images->vinyl_placeholders[1] = MovieTextureAt(kVinylMovie, 175);
  SaveStickerPlaceholders(images);
}

// TuningScreen::LoadInteriorSlots: car 10 has no fifth interior slot.
void LoadInteriorSlots(TuningScreen* screen) {
  const Car* car = reinterpret_cast<const Car*>(TuningGarageCar(screen).car);
  if (car->car_id == 10) {
    screen->slot_available[4] = 0;
  }
}

// TuningScreen::SetUp: the screen's copy of the save's money, day and career pick, the
// selected garage car's spec (its price class, the body kits, the interior's slots), then
// the part tables loaded from the car and the save.
void SetUpTuningScreen(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 4128);
  SaveData* save = SaveDataOf(0);
  screen->save = save;
  const u32_be* pick = reinterpret_cast<const u32_be*>(&save->unknown_8);
  for (int i = 0; i < 5; i++) {
    screen->save_copy[i] = uint32_t(pick[i]);
  }
  screen->money = int32_t(uint32_t(save->unknown_6116));
  const int32_t day = save->day;
  screen->day = day > 999 ? 999 : day;
  screen->weekday = day % 7;

  // The car rebuilt on the frame for its spec.
  const SavedCar& saved = save->garage.Selected();
  Car* car = At<Car>(frame.Local(176));
  race_setup::InitCar(g, car);
  g.Call(sub_8258CB90, car, &saved, SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  const SpecBlock2* spec = At<SpecBlock2>(g.Call(sub_820C4360, car));  // Car::Record1888
  screen->turbo = spec->turbo;
  screen->unknown_20788 = spec->unknown_130;
  int32_t price_class = 0;
  if (reinterpret_cast<const Car*>(saved.car)->car_id == 8) {
    price_class = 4;
  } else if (spec->turbo == 1) {
    price_class = spec->engine_type == 7 ? 2 : 0;
  } else if (spec->turbo == 0) {
    price_class = spec->engine_type == 7 ? 3 : 1;
  }
  screen->parts.price_class = price_class;

  // Its body kits counted from its part tables, copied as the original copies them.
  const uint32_t car_id = reinterpret_cast<const Car*>(screen->save->garage.Selected().car)->car_id;
  uint32_t parts[CarParams::kPartTables];
  GetCarParts(car_id, parts);
  u32_be* found = At<u32_be>(frame.Local(128));
  for (int i = 0; i < CarParams::kPartTables; i++) {
    found[i] = parts[i];
  }
  g.Call(sub_8258CB90, frame.Local(80), found, 36u);  // memcpy
  const uint32_t kits = g.Call(sub_820CBAC0, frame.Local(80));  // Params::CountBodyKits
  screen->has_third_type = kits == 1 ? 0 : 1;
  for (u32_be& slot : screen->slot_available) {
    slot = 1;
  }
  LoadInteriorSlots(screen);
  screen->has_sixth_type = spec->unknown_120 != 0 ? 1 : 0;
  LoadCurrentChoices(g, screen);
  for (u32_be& available : screen->aero_available) {
    available = 1;
  }
  g.Call(sub_821DC5A0, screen);  // TuningScreen::SetAeroAvailability
  LoadOwnedParts(g, screen);
  SetPrices(screen);
  LoadUnlockedParts(screen);
}

// TuningMachine::Start: the screen set up from the selected garage car, the menu drawn
// and the main menu's first command queued, then the fade in.
void StartTuningScreen(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 1216);
  screen->money = kFullMoney;
  screen->unknown_25100 = 0;
  screen->unknown_25104 = 0;
  screen->refresh = 1;
  screen->unknown_25124 = uint8_t(kNone);
  screen->unknown_9712 = 0;
  screen->unknown_9716 = 1;
  screen->unknown_9720 = 0;
  screen->unknown_9724 = 0;
  screen->unknown_9732 = 0;
  screen->pages_enabled = 1;
  screen->unknown_25072 = 1;
  screen->unknown_25076 = 0;
  screen->unknown_25080 = 4;
  screen->category = 0;
  screen->state = TuningState::kMainMenu;
  screen->save = SaveDataOf(0);
  ComputeCarStats(g, screen, At<PowerCurve>(frame.Local(96)));
  SaveDecalPlaceholders(&screen->decal_images);
  SetUpTuningScreen(g, screen);
  screen->busy_icon[0] = 0;
  screen->busy_icon[1] = kTuningMovie;
  screen->busy_icon[2] = kBusyLoop;
  screen->busy_icon[3] = kBusyShow;
  screen->busy_icon[4] = kBusyHide;
  ResetPose(g, FindMovie(kTuningMovie));
  RefreshTuningScreen(g, screen);

  ResetCommandQueue(screen->pages, screen->state);
  MenuCursor* menu = screen->category_menu;
  const int32_t category = screen->category;
  menu->first_row = 0;
  menu->last_row = 6;
  menu->wraps = 1;
  menu->moved = 0;
  menu->row = category;
  menu->previous_row = category;
  menu->unknown_44 = 0;
  menu->unknown_56 = 0;
  menu->unknown_60 = 8;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  QueueCommands(screen->pages, 0, -1, screen->state);
  ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
}

// TuningMachine::Unload: the shop's movie finished; the three deleted when the screen
// deletes them.
void UnloadTuningScreen(Guest& g, TuningScreen* screen) {
  if (screen->movies_loaded != 0) {
    FinishMovie(g, FindMovie(kTuningMovie));
  }
  if (screen->deletes_movies != 0) {
    DeleteMovie(g, kTuningMovie);
    DeleteMovie(g, kVinylMovie);
    DeleteMovie(g, kStickerMovie);
    screen->movies_loaded = 0;
  }
}

// TuningMachine::Close
void CloseTuningScreen(TuningScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = kClosing;
  QueueMessage(dispatcher, kCloseMessage);
}

// TuningMachine::Destroy: the queue and the two menus freed.
void DestroyTuningScreen(Guest& g, TuningScreen* screen) {
  g.Call(sub_82292D70, screen->pages, 0u, kMemRelease);          // VirtualFree
  g.Call(sub_82292D70, screen->category_menu, 0u, kMemRelease);  // VirtualFree
  g.Call(sub_82292D70, screen->editor_menu, 0u, kMemRelease);    // VirtualFree
}

// TuningMachine::OnNoticeClosed: after the notice of state 10 the history is popped back
// to the menu the category returns to, the queue and the category menu reset, and that
// menu's first commands queued.
void TuningNoticeClosed(Guest& g, TuningScreen* screen) {
  if (screen->state != 10) {
    return;
  }
  screen->unknown_9732 = 1;
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  if (screen->category == 2) {
    ResetCommandQueue(screen->pages, PopHistoryTo(screen, TuningState::kMainMenu));
    ResetCategoryMenu(g, screen);
  } else {
    const bool paint = screen->category == 5 && screen->item == 0;
    const bool interior_3 = screen->category == 6 && screen->item == 3;
    int32_t state = TuningState::kCategoryMenu;
    if (paint) {
      state = 15;
    } else if (interior_3 && screen->interior_3_mode == 0) {
      state = 53;
    } else if (interior_3 && screen->interior_3_mode == 1) {
      state = 56;
    }
    ResetCommandQueue(screen->pages, PopHistoryTo(screen, state));
    if (screen->category == 4) {
      ResetCategoryMenu(g, screen);
      MenuCursor* menu = screen->category_menu;
      menu->wrapped = 0;
      menu->shoulders_step_rows = 0;
      menu->unknown_48 = screen->unknown_25100;
      menu->unknown_52 = screen->unknown_25104;
    } else if (!(screen->category == 5 && screen->item == 0) &&
               !(screen->category == 6 && screen->item == 3)) {
      ResetCategoryMenu(g, screen);
    }
  }
  ScreenPages* pages = screen->pages;
  const int32_t state = screen->state;
  switch (state) {
    case TuningState::kMainMenu:
      QueueCommands(pages, 64, 0, state);
      break;
    case TuningState::kCategoryMenu:
      QueueCommands(pages, 64, 2, state);
      break;
    case 15:
      QueueCommands(pages, 64, 7, state);
      break;
    case 53:
      QueueCommands(pages, 64, 54, state);
      break;
    case 56:
      screen->unknown_9716 = 0;
      screen->unknown_9720 = 0;
      QueueCommands(pages, 57, kNone, state);
      break;
  }
}

// TuningMachine::OnDialogClosed: after the equip question the dialog's texts are put
// back and message 34 posted; the input pages run again.
void TuningDialogClosed(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->state == TuningState::kConfirmEquip) {
    UiMovie* dialog = FindMovie(kTuningDialogMovie);
    SetMovieText(g, dialog, 0, 15);
    SetSceneText(g, dialog, 1, 3, 2);
    SetSceneText(g, dialog, 1, 4, 3);
    dialog->cursor = 0;
    QueueMessage(dispatcher, kEquipAsked);
  }
  screen->pages_enabled = 1;
}

// TuningMachine::OnDialogNo: a question answered no (or backed out of), by the state that
// asked it. 9 (the equip question): one step back, the category menu kept unless it's
// exterior item 0 or interior item 3 (always reset past 8 rows; aero item 4 asks for its
// decal word again), and the page's command queued again. 11 (the purchase question): back
// to the category's menu (as OnNoticeClosed). 12 and 13 (the paint and light kit
// questions): one step back and the page's commands queued. 14: back to the menu the item
// returns to. 35 to 37 (the vinyl editor's): back to its layer pages. Then the sticker
// editor's questions (StickerDialogNo).
void TuningDialogNo(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 96);
  auto pop = [screen] {
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = *guest::Element<i32_be>(AddressOf(screen->history), screen->history_depth);
  };
  auto reset_queue = [screen] { ResetCommandQueue(screen->pages, screen->state); };
  auto queue = [screen](int32_t command, int32_t after) {
    QueueCommands(screen->pages, command, after, screen->state);
  };
  auto shows = [screen](int32_t category, uint8_t item) {
    return screen->category == category && screen->item == item;
  };
  auto keeps_menu = [&] { return shows(5, 0) || shows(6, 3); };
  auto restore_menu_window = [screen] {
    MenuCursor* menu = screen->category_menu;
    menu->unknown_48 = screen->unknown_25100;
    menu->unknown_52 = screen->unknown_25104;
  };
  const int32_t asked = screen->state;
  if (asked == 9) {
    screen->dialog_cursor = 0;
    screen->unknown_9724 = 1;
    screen->refresh = 1;
    screen->unknown_9740[2] = uint32_t(int32_t(screen->category_menu->row));
    pop();
    reset_queue();
    if (int32_t(g.Call(sub_821CB2E8, screen)) > 8) {  // TuningScreen::PageItemCount
      ResetCategoryMenu(g, screen);
    } else if (!keeps_menu()) {
      ResetCategoryMenu(g, screen);
      if (shows(4, 4)) {
        screen->unknown_9712 = 1;
      }
    }
    switch (screen->state) {
      case 5:
        queue(3, kNone);
        break;
      case 6:
        queue(4, kNone);
        break;
      case 7:
        queue(5, kNone);
        break;
      case 8:
        queue(6, kNone);
        break;
      case 17:
        queue(9, kNone);
        break;
      case 55:
        queue(56, kNone);
        break;
      case 56:
        queue(57, kNone);
        break;
    }
  } else if (asked == 11) {
    screen->unknown_9732 = 1;
    const bool interior_3 = shows(6, 3);
    if (screen->category == 2) {
      PopHistoryTo(screen, TuningState::kMainMenu);
    } else if (shows(5, 0)) {
      screen->unknown_25232[2] = 1;
      PopHistoryTo(screen, 15);
    } else if (interior_3 && screen->interior_3_mode == 0) {
      PopHistoryTo(screen, 53);
    } else if (shows(6, 3) && screen->interior_3_mode == 1) {
      PopHistoryTo(screen, 56);
    } else {
      PopHistoryTo(screen, TuningState::kCategoryMenu);
    }
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    reset_queue();
    if (screen->category == 4 || !keeps_menu()) {
      ResetCategoryMenu(g, screen);
    }
    if (screen->category == 4) {
      restore_menu_window();
    }
    switch (screen->state) {
      case TuningState::kMainMenu:
        queue(64, 0);
        break;
      case TuningState::kCategoryMenu:
        queue(64, 2);
        break;
      case 15:
        queue(64, 7);
        break;
      case 53:
        queue(64, 54);
        break;
      case 56:
        screen->unknown_9716 = 0;
        screen->unknown_9720 = 0;
        queue(57, kNone);
        break;
      case 57:
        queue(64, 58);
        break;
    }
  } else if (asked == 12 || asked == 13) {
    // The paint (item 4) and the light kits' (item 5, kinds 0 and 1) questions.
    int32_t page = -1;
    if (shows(5, 4)) {
      page = 10;
      screen->unknown_9732 = 1;
    } else if (shows(5, 5) && screen->light_kit_kind == 0) {
      page = 13;
    } else if (shows(5, 5) && screen->light_kit_kind == 1) {
      page = 14;
    }
    if (page != -1) {
      screen->refresh = 1;
      screen->unknown_9724 = 1;
      pop();
      reset_queue();
      if (asked == 12) {
        queue(page, kNone);
      } else {
        queue(64, page);
      }
    }
  } else if (asked == 14) {
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    if ((shows(4, 3) && screen->type == 1) || (shows(4, 9) && screen->type == 0)) {
      screen->unknown_9732 = 1;
      PopHistoryTo(screen, TuningState::kCategoryMenu);
      reset_queue();
      ResetCategoryMenu(g, screen);
      restore_menu_window();
      queue(64, 2);
    } else if (shows(5, 5)) {
      PopHistoryTo(screen, 19);
      reset_queue();
      queue(64, 11);
    } else if (shows(6, 3) && screen->interior_3_mode == 0) {
      screen->unknown_9732 = 1;
      PopHistoryTo(screen, 53);
      reset_queue();
      queue(64, 54);
    } else if (shows(6, 3) && screen->interior_3_mode == 1) {
      screen->unknown_9732 = 1;
      PopHistoryTo(screen, 56);
      reset_queue();
      queue(64, 57);
    }
  } else if (asked == 35 || asked == 36) {
    screen->unknown_9716 = 0;
    screen->refresh = 1;
    PopHistoryTo(screen, 24);
    reset_queue();
    if (shows(5, 6)) {
      queue(16, kNone);
    }
  } else if (asked == 37) {
    if (shows(5, 6) || shows(5, 7)) {
      PopHistoryTo(screen, 25);
      reset_queue();
      queue(64, 17);
    }
  }
  StickerDialogNo(g, screen);
}

}  // namespace game

#define SBX_TUNING_MACHINE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                    \
  if (!game::On()) {                      \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  guest::Guest g(ctx, base);

// TuningMachine::Init: r3 the screen.
extern "C" REX_FUNC(sub_821E5928) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821E5928)
  game::InitTuningMachine(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningMachine::Create: r3 the screen. The original keeps the screen in its caller's
// parameter area.
extern "C" REX_FUNC(sub_821CCA00) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CCA00)
  constexpr uint32_t kCallerParameterArea = 20;
  *guest::At<guest::u32_be>(ctx.r1.u32 + kCallerParameterArea) = ctx.r3.u32;
  game::CreateTuningScreen(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821CA2E8) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CA2E8)
  game::OpenTuningMovies(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821CCF20) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CCF20)
  game::WaitForTuningMovies(guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821E5728) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821E5728)
  game::StartTuningScreen(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r4 the mode's dispatcher.
extern "C" REX_FUNC(sub_821D4E38) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821D4E38)
  game::UnloadTuningScreen(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821D4EB8) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821D4EB8)
  game::CloseTuningScreen(guest::At<game::TuningScreen>(ctx.r3.u32), guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_821CA280) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CA280)
  game::DestroyTuningScreen(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821D6CD8) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821D6CD8)
  game::TuningDialogClosed(g, guest::At<game::TuningScreen>(ctx.r3.u32), guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_821CCFC0) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CCFC0)
  game::TuningDialogNo(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821CDDF0) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821CDDF0)
  game::TuningNoticeClosed(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningMachine::ZeroRecord16: r4 the record.
extern "C" REX_FUNC(sub_821FC680) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821FC680)
  game::ResetLayout(guest::At<game::TuningLayout>(ctx.r4.u32));
}

// DecalImages::Reset: r3 the images.
extern "C" REX_FUNC(sub_821FC6D0) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821FC6D0)
  game::ResetDecalImages(guest::At<game::DecalImages>(ctx.r3.u32));
}

// DecalImages::SavePlaceholders: r3 the images.
extern "C" REX_FUNC(sub_82205F30) {
  SBX_TUNING_MACHINE_FALLBACK(sub_82205F30)
  game::SaveDecalPlaceholders(guest::At<game::DecalImages>(ctx.r3.u32));
}

// DecalImages::SavePlaceholders14: r3 the images.
extern "C" REX_FUNC(sub_821F6C70) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821F6C70)
  game::SaveStickerPlaceholders(guest::At<game::DecalImages>(ctx.r3.u32));
}

// TuningScreen::LoadInteriorSlots: r3 the screen.
extern "C" REX_FUNC(sub_821DC6C0) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821DC6C0)
  game::LoadInteriorSlots(guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::SetUp: r3 the screen.
extern "C" REX_FUNC(sub_821DFF48) {
  SBX_TUNING_MACHINE_FALLBACK(sub_821DFF48)
  game::SetUpTuningScreen(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}
