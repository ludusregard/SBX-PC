// The tuning screen's commands and the menu's small display steps.

#include <optional>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_registry.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/garage_stage.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/race_setup.h"
#include "game/sticker_editor.h"
#include "game/tuning_addons.h"
#include "game/tuning_data.h"
#include "game/tuning_pages.h"
#include "game/tuning_screen.h"
#include "game/type67_modes.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/power_graph.h"
#include "game/sticker_editor.h"
#include "game/vinyl_editor.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "game/units.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using base::TruncateToInt32;


constexpr uint32_t kNumberString = 8;
constexpr float kRowHeight = 40.0f;  // 0x82001F88
constexpr float kFreeLookX = 144.0f;  // 0x820085E8
constexpr float kZero = 0.0f;  // 0x82000A24
constexpr float kOne = 1.0f;  // 0x82000A20
constexpr float kMinusOne = -1.0f;  // 0x82001BD8
constexpr float kFullTurn = 360.0f;  // 0x82002204
constexpr float kBarWidth = 480.0f;  // 0x8200B4EC
constexpr float kDegreesToRadians = std::bit_cast<float>(0x3C8EFA35u);  // 0x82002920
constexpr float kLightKitScale = std::bit_cast<float>(0x3B360B61u);  // 0x820021BC, 1/360
constexpr float kHalf = 0.5f;  // 0x82001BDC

// The editors' hold buttons.
constexpr uint32_t kPreviewHold = 163;
constexpr uint32_t kSoloHold = 164;

GarageStageHolder* Stand() { return At<StandScreens>(*At<u32_be>(kStandScreens))->holder; }

// A node by its address, 0 included: the originals read and write a missing node's words
// at their offsets from address 0.
template <typename T>
T* NodeAt(T* node) {
  return reinterpret_cast<T*>(guest::Host(AddressOf(node)));
}

MovieNode* FindNode(UiMovie* movie, int32_t scene, int32_t index) {
  return NodeAt(UiMovieFindNode(movie, scene, index));
}

MovieNode* ChildNode(MovieNode* node, uint32_t index) {
  return NodeAt(Child(reinterpret_cast<MovieGroup*>(node), index));
}

// UiMovie::ShowNode and HideNode (sub_8211ADD0, sub_8211AE18).
void SetNodeVisible(UiMovie* movie, int32_t scene, int32_t index, uint32_t visible) {
  FindNode(movie, scene, index)->visible = visible;
}

void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t index, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, index, entry);  // UiMovie::SetNodeTexture
}

// A named animation restarted.
void Replay(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next) {
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, with_next, 0, 0, 0);
}

// The child nodes `children` of a node hidden.
void HideChildren(MovieNode* node, std::initializer_list<uint32_t> children) {
  for (uint32_t child : children) {
    ChildNode(node, child)->visible = 0;
  }
}

}  // namespace

// TuningScreen::Command35: the sticker slots animated, then the command ends.
void TuningCommand35(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 96);
  AnimateStickerSlots(g, screen, 1u);
  FinishCommand(screen->pages);
}

// TuningScreen::Command32Done: for car 0 the sticker editor's areas 6 and 7 grayed out.
void TuningCommand32Done(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kStickerMovie);
  if (screen->unknown_33508 != 0) {
    SetNodeColor(g, movie, 3, 11, 1);
    SetNodeColor(g, movie, 3, 12, 1);
  }
}

// TuningScreen::Command46: the edited sticker placed and the editor's texts set.
void TuningCommand46(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t slot = screen->editor_slot;
  const uint32_t area = screen->editor_page;
  const uint32_t id = *guest::Element<u32_be>(AddressOf(screen->sticker_ids), area * 5 + slot);
  game::PlaceStickerNode(g, screen, id, slot, &screen->decal);  // TuningScreen::PlaceStickerNode
  game::SetStickerEditTexts(g, screen);  // TuningScreen::SetStickerEditTexts
  FinishCommand(screen->pages);
}

// TuningScreen::HidePartMarks: the six part rows' marks hidden.
void HidePartMarks(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  for (int32_t row = 0; row < 6; row++) {
    HideChildren(FindNode(movie, 1, 14 + row), {3, 4, 5});
  }
}

// TuningScreen::UpdateListCounter: the wheel list's "model / last".
void UpdateListCounter(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kTuningMovie);
  SetText(g, movie, 1, 23, kNumberString, uint32_t(int32_t(screen->wheel_model) + 1));
  SetText(g, movie, 1, 24, 450);
  SetText(g, movie, 1, 25, kNumberString, uint32_t(int32_t(screen->wheel_last_model) + 1));
}

// TuningScreen::SetPartName: the wheel's name string (377 for wheel 0, else 1000 plus its
// number), from a table the original builds on its frame.
void SetPartName(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 848);
  UiMovie* movie = FindMovie(kTuningMovie);
  const uint32_t names = frame.Local(96);
  *At<i32_be>(names) = 377;
  for (int32_t number = 1; number < 180; number++) {
    *guest::Element<i32_be>(names, uint32_t(number)) = 1000 + number;
  }
  const int32_t number = WheelNumber(uint32_t(int32_t(screen->wheel_brand)), screen->wheel_model);
  if (const std::optional<uint32_t> addon = tuning_addons::WheelName(number)) {
    SetText(g, movie, 1, 20, *addon);  // an addon wheel: past the frame's table
    return;
  }
  const int32_t name = *guest::Element<i32_be>(names, uint32_t(number));
  SetText(g, movie, 1, 20, uint32_t(name));
}

// TuningScreen::Command31: the vinyl editor's page animation in states 23 and 24.
void TuningCommand31(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kVinylMovie);
  screen->unknown_9720 = 1;
  if (screen->state == 23) {
    Replay(g, movie, 220, 1);
  } else if (screen->state == 24) {
    Replay(g, movie, 222, 1);
  }
}

// TuningScreen::RefitAxles: a car made from the garage car on the frame, flagged and
// refreshed, and the stand's axles fitted to it.
void RefitAxles(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 4000);
  const SavedCar& saved = TuningGarageCar(screen);
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(&saved), SavedCar::kCarBytes);  // memcpy
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  GarageStageFitAxles(g, Stand(), AddressOf(car));  // GarageStage::FitAxles
}

// TuningScreen::ShowInteriorPicture: the picture node shown with the type's texture
// (`picture` plus the type's base), or hidden.
void ShowInteriorPicture(Guest& g, TuningScreen* screen, bool show, int32_t picture) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (!show) {
    SetNodeVisible(movie, -1, 0, 0);
    return;
  }
  SetNodeVisible(movie, -1, 0, 1);
  MoviePicture* node = reinterpret_cast<MoviePicture*>(ChildNode(FindNode(movie, -1, 0), 0));
  switch (screen->type) {
    case 1:
      node->texture_entry = uint32_t(picture);
      break;
    case 2:
      node->texture_entry = uint32_t(picture + 4);
      break;
    case 3:
      node->texture_entry = uint32_t(picture + 8);
      break;
    case 4:
      node->texture_entry = uint32_t(picture + 11);
      break;
  }
}

// TuningScreen::Command9: on its first run the help animation (61) restarted; ended when
// asked to.
void TuningCommand9(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 61, 1);
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
  }
}

// TuningScreen::HideTireMarks: the two tire nodes' marks hidden.
void HideTireMarks(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  HideChildren(FindNode(movie, 30, 0), {11, 10, 1});
  HideChildren(FindNode(movie, 33, 0), {11, 10, 1});
}

// TuningScreen::Command20: the vinyl editor's page `from` animation, then `to`'s, on the
// layer page (page 0) or the image page (page 1).
void TuningCommand20(Guest& g, TuningScreen* screen, int32_t from, int32_t to) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  int32_t to_named;
  if (screen->editor_page == 0) {
    Replay(g, movie, (from + 51) * 4, 1);
    to_named = to * 4 + 203;
  } else if (screen->editor_page == 1) {
    Replay(g, movie, from * 4 + 178, 1);
    to_named = to * 4 + 177;
  } else {
    return;
  }
  Replay(g, movie, to_named, 0);
}

// TuningScreen::RefreshMovie14: the sticker editor's header (money, day, weekday) and
// its fixed nodes.
void RefreshStickerHeader(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kStickerMovie);
  SetText(g, movie, 0, 9, 9, uint32_t(int32_t(screen->money)));
  SetText(g, movie, 0, 13, kNumberString, uint32_t(int32_t(screen->day)));
  SetNodeTexture(g, movie, 0, 11, uint32_t(int32_t(screen->weekday)));
  for (int32_t index : {2, 10, 8, 9}) {
    SetNodeVisible(movie, 1, index, 0);
  }
  SetNodeTexture(g, movie, 1, 6, 1);
  SetNodeTexture(g, movie, 1, 7, 1);
}

// TuningScreen::PreviewLightKit: the light kit page's values on the stand (states 21
// and 22), the colors scaled to 0 to 1.
void PreviewLightKit(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  const int32_t group = screen->light_kit_group;
  int32_t kind;
  int32_t value;
  int32_t red;
  int32_t green;
  int32_t blue;
  if (screen->state == 21) {
    kind = 1;
    value = screen->light_kit_a[3];
    red = screen->light_kit_a[0];
    green = screen->light_kit_a[1];
    blue = screen->light_kit_a[2];
  } else if (screen->state == 22) {
    kind = int32_t(screen->light_kit_b[0]) + 2;
    value = screen->light_kit_b[2];
    red = *guest::Element<i32_be>(AddressOf(screen->light_kit_colors_a), uint32_t(group));
    green = *guest::Element<i32_be>(AddressOf(screen->light_kit_colors_b), uint32_t(group));
    blue = screen->light_kit_b[1];
  } else {
    return;
  }
  g.ctx.f1.f64 = float(red) * kLightKitScale;
  g.ctx.f2.f64 = float(green) * kLightKitScale;
  g.ctx.f3.f64 = float(blue) * kLightKitScale;
  GarageStageSetLightKit(g, Stand(), group, kind, value, float(g.ctx.f1.f64), float(g.ctx.f2.f64), float(g.ctx.f3.f64));  // GarageStage::SetLightKit
}


// TuningScreen::UpdateBusyIcon: the busy icon shown while the stand is busy, hidden after.
void UpdateBusyIcon(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  if (int32_t(screen->busy_icon[1]) <= -1) {
    return;
  }
  UiMovie* movie = FindMovie(screen->busy_icon[1]);
  const uint32_t busy = GarageStageIsBusy(g, Stand());  // GarageStage::IsBusy
  const uint32_t shown = screen->busy_icon[0];
  if (busy != 0) {
    if (shown == 0) {
      screen->busy_icon[0] = 1;
      Replay(g, movie, int32_t(screen->busy_icon[2]), 1);
      Replay(g, movie, int32_t(screen->busy_icon[3]), 1);
      LoopNamed(movie, int32_t(screen->busy_icon[3]));
    }
  } else if (shown == 1) {
    screen->busy_icon[0] = 0;
    UiMovieFinishNamed(g, movie, int32_t(screen->busy_icon[3]));
    Replay(g, movie, int32_t(screen->busy_icon[4]), 1);
  }
}

// TuningScreen::ShowPartMarks: a wheel row's marks for the wheels on the car (front,
// rear or both) by the wheel page's part.
void ShowPartMarks(TuningScreen* screen, MovieNode* row, uint32_t group, int32_t index) {
  const int32_t number = WheelNumber(group, index);
  const bool front = screen->wheel_current[1] == number;
  const bool rear = screen->wheel_current[2] == number;
  int32_t mark = -1;  // 4 the front, 3 the rear.
  switch (int32_t(screen->wheel_part)) {
    case 0:
      if (front && rear) {
        ChildNode(row, 5)->visible = 1;
        return;
      }
      mark = front ? 4 : rear ? 3 : -1;
      break;
    case 1:
      mark = front ? 4 : -1;
      break;
    case 2:
      mark = rear ? 3 : -1;
      break;
  }
  if (mark != -1) {
    ChildNode(row, 5)->visible = 1;
    ChildNode(row, uint32_t(mark))->visible = 1;
  }
}

// TuningMachine::StickerDialogNo: the sticker editor's questions (states 50 to 52)
// answered no: back to the slot menu (39) or the operation menu (40).
void StickerDialogNo(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 96);
  const int32_t state = screen->state;
  if (state == 50 || state == 51) {
    screen->state = 39;
    ResetCommandQueue(screen->pages, 39);
    ScreenPages* pages = screen->pages;
    if (screen->state != pages->page) {
      pages->unknown_8 = pages->page;
    }
    pages->page = screen->state;
    pages->pending = -1;
    pages->pending_after = -1;
    SetNodeVisible(FindMovie(kStickerMovie), 1, 1, 0);
  } else if (state == 52) {
    screen->state = 40;
    ResetCommandQueue(screen->pages, 40);
    QueueCommands(screen->pages, 64, 36, screen->state);
  }
}

// GarageStage::FitSelectedCar: the stand fitted to the selected garage car with its
// levels 16 and 17 set to `level_16` and `level_17` (put back after).
void FitSelectedCar(Guest& g, GarageStageHolder* holder, uint8_t level_16, uint8_t level_17) {
  guest::StackFrame frame(g.ctx, 4048);
  SavedCar& saved = SaveDataOf(0)->garage.Selected();
  CarSettings& settings = reinterpret_cast<Car*>(saved.car)->settings;
  const uint8_t old_16 = settings.levels[16];
  const uint8_t old_17 = settings.levels[17];
  settings.levels[16] = level_16;
  settings.levels[17] = level_17;
  Car* car = At<Car>(frame.Local(96));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(&saved), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  GarageStageFitCar(g, holder, AddressOf(car));  // GarageStage::FitCar
  settings.levels[16] = old_16;
  settings.levels[17] = old_17;
}

// TuningScreen::Command54: on its first run the shop's animation 1001 restarted (or, when
// the command ends at once, played and finished); ended when asked to.
void TuningCommand54(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      UiMoviePlayNamed(g, movie, 1001, 0, 0, 0, 0);
      UiMovieFinishNamed(g, movie, 1001);
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 1001, 0);
    }
    screen->unknown_9716 = 0;
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::PlayIntro: on its first run scene 9's animation looped and the shop's
// intro played (or, when the command ends at once, played and finished).
void PlayTuningIntro(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 == 0) {
    return;
  }
  UiMovieFinish(g, movie, 9, 0);
  UiMoviePlay(g, movie, 9, 0, 1u, 0u, 0u, 0u);
  UiMovieLoop(movie, 9, 0);
  if (screen->unknown_9720 != 0) {
    UiMoviePlay(g, movie, -1, 0, 0u, 0u, 0u, 0u);
    UiMovieFinish(g, movie, -1, 0);
    FinishCommand(screen->pages);
    screen->unknown_9720 = 0;
  } else {
    UiMovieFinish(g, movie, -1, 0);
    UiMoviePlay(g, movie, -1, 0, 0u, 0u, 0u, 0u);
  }
  screen->unknown_9716 = 0;
}

// TuningScreen::Command44: the sticker editor's menu moved (161 left, 162 right) through
// the slots, then the page redrawn.
void TuningCommand44(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kStickerMovie);
  MenuCursor* menu = screen->editor_menu;
  int32_t row = menu->row;
  const int32_t previous = menu->previous_row;
  const int32_t moved = row - previous;
  UiMovieFinishNamed(g, movie, 162);
  UiMovieFinishNamed(g, movie, 161);
  if (moved != 0) {
    const bool right = moved == 1 || moved < -1;
    UiMoviePlayNamed(g, movie, right ? 162 : 161, 1, 0, 0, 0);
    row = int32_t(game::StepUnlockedSticker(screen, previous, right ? 1 : -1));  // TuningScreen::StepUnlockedSticker
  }
  const int32_t old_row = menu->row;
  menu->row = row;
  menu->previous_row = old_row;
  ShowStickerPicker(g, screen, 1u);  // TuningScreen::ShowStickerPicker
  FinishCommand(screen->pages);
}

// The mode's dialog asks `question`; message 34 posted.
void AskQuestion(Guest& g, MessageDispatcher* dispatcher, uint32_t question) {
  UiMovie* dialog = FindMovie(kTuningDialogMovie);
  SetText(g, dialog, -1, 0, question);
  SetText(g, dialog, 1, 3, 2);
  SetText(g, dialog, 1, 4, 3);
  dialog->cursor = 0;
  QueueMessage(dispatcher, 34);
}

// The editors' questions: 18 keep, 19 discard, 16 remove.
int32_t EditorQuestion(int32_t state, int32_t keep_state) {
  if (state == keep_state) {
    return 18;
  } else if (state == keep_state + 1) {
    return 19;
  } else if (state == keep_state + 2) {
    return 16;
  }
  return -1;
}

// TuningScreen::Command30: the input pages stopped; in the vinyl editor's questions
// (states 35 to 37) the question asked.
void TuningCommand30(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 128);
  screen->pages_enabled = 0;
  const int32_t question = EditorQuestion(screen->state, 35);
  if (question != -1) {
    AskQuestion(g, dispatcher, uint32_t(question));
  }
}

// TuningScreen::Command52: the same for the sticker editor (states 50 to 52); its node
// 1 shown.
void TuningCommand52(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kStickerMovie);
  screen->pages_enabled = 0;
  const int32_t question = EditorQuestion(screen->state, 50);
  if (question != -1) {
    AskQuestion(g, dispatcher, uint32_t(question));
  }
  SetNodeVisible(movie, 1, 1, 1);
}

// TuningScreen::PreviewParts: the aero parts on the stand: all of them (`which` 0, then
// stand action 9) or one body kit set (action 10); the bonnet's choice is remapped while
// has_sixth_type is set.
void PreviewParts(Guest& g, TuningScreen* screen, int32_t which) {
  guest::StackFrame frame(g.ctx, 96);
  const TuningPartTables& t = screen->parts;
  int32_t bonnet = t.aero_3.current;
  if (screen->has_sixth_type != 0) {
    bonnet = bonnet == 0 ? 0 : bonnet == 1 ? 13 : bonnet - 1;
  }
  int32_t action;
  if (which == 0) {
    GarageStageSetParts(g, Stand(), {uint32_t(t.aero[0].current), uint32_t(t.aero[2].current),
                                           uint32_t(t.aero[1].current),
                                           uint32_t(t.aero_5_to_8[3].current),
                                           uint32_t(t.unknown_36368), uint32_t(bonnet)});  // GarageStage::SetParts
    action = 9;
  } else {
    GarageStageSetAeroSet(g, Stand(), which - 1, uint32_t(t.unknown_36368), bonnet);  // GarageStage::SetAeroSet
    action = 10;
  }
  if (t.aero_4_current == 1 && t.unknown_36376 == 0) {
    screen->stand_action = action;
  }
}

// TuningScreen::HideNode19: the shop's node 19 (the menu's price line, probably) hidden
// where the choice is the car's own or the state has none.
void HideNode19(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kTuningMovie);
  bool hide = false;
  switch (int32_t(screen->state)) {
    case 5:
      hide = screen->category == 3 || screen->level == 0;
      break;
    case 6:
      if (screen->category == 4 && screen->item == 3) {
        hide = screen->has_sixth_type != 0 ? screen->type <= 1 : screen->type == 0;
      } else if (screen->category == 0 && screen->item == 2) {
        hide = screen->level == 0;
      } else {
        hide = screen->type == 0;
      }
      break;
    case 8:
      hide = screen->category == 5 && screen->item == 1 && screen->option == 0;
      break;
    case 54:
      hide = screen->unknown_33548 == 0;
      break;
    case 56:
      hide = screen->unknown_33564 == 4;
      break;
    case 9:
    case 10:
    case 11:
    case 14:
    case 15:
      hide = true;
      break;
  }
  if (hide) {
    SetNodeVisible(movie, -1, 19, 0);
  }
}

// TuningScreen::Command58: on its first run the animations 143 and 1012 restarted; the
// interior slot's animation looped; ended when asked to.
void TuningCommand58(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 143, 1);
    Replay(g, movie, 1012, 0);
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  Replay(g, movie, int32_t(screen->unknown_33576[0]) + 111, 1);
  LoopNamed(movie, int32_t(screen->unknown_33576[0]) + 111);
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::Command17: the vinyl editor's operation menu: on its first run its
// animation 221 restarted (or the command ended at once); the cursor at the operation.
void TuningCommand17(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 221, 1);
    }
    screen->unknown_9716 = 0;
  }
  MovieNode* cursor = FindNode(movie, 10, 0);
  const int32_t row = screen->editor_operation;
  cursor->y = float(row) * kRowHeight;
  Replay(g, movie, screen->editor_operation + 49, 1);
  LoopNamed(movie, screen->editor_operation + 49);
}

// TuningScreen::Command12: the light kit page: on its first run its animation 983
// restarted; the cursor at the kind's row; ended when asked to.
void TuningCommand12(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 983, 1);
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  MovieNode* cursor = FindNode(movie, 37, 0);
  cursor->y = float(int32_t(uint32_t(int32_t(screen->light_kit_kind)) * 40));
  Replay(g, movie, screen->light_kit_kind + 926, 1);
  LoopNamed(movie, screen->light_kit_kind + 926);
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::Command56: a cockpit page: on its first run its animation 999 restarted and
// the cursor placed at the row; the row's animation looped; ended when asked to.
void TuningCommand56(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 999, 0);
    MovieNode* cursor = FindNode(movie, 32, 1);
    cursor->y = float(int32_t(uint32_t(int32_t(screen->unknown_33556)) * 40));
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  Replay(g, movie, screen->unknown_33556 + 771, 1);
  LoopNamed(movie, screen->unknown_33556 + 771);
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// A help line (scene `scene`'s node 0) set to `string` and scrolled from its start.
void SetHelpLine(Guest& g, UiMovie* movie, int32_t scene, uint32_t string) {
  UiMovieRestartTextScroll(g, movie, scene, 0);      // UiMovie::RestartScroll
  SetText(g, movie, scene, 0, string);
  UiMovieScrollText(g, movie, scene, 0, 1u);
}

// The editors' help line (scene 2).
void SetHelpLine(Guest& g, UiMovie* movie, uint32_t string) { SetHelpLine(g, movie, 2, string); }

// A sticker editor menu moved: the old row's animation (`base` plus the row) stopped,
// the arrow's (`up`, `down`) played for a one-row move, else the cursor (the node's
// child 0) placed at once.
void MoveStickerCursor(Guest& g, TuningScreen* screen, int32_t base, int32_t up, int32_t down,
                       int32_t scene, int32_t index) {
  UiMovie* movie = FindMovie(kStickerMovie);
  const MenuCursor* menu = screen->editor_menu;
  const int32_t previous = menu->previous_row;
  const int32_t row = menu->row;
  const int32_t moved = row - previous;
  UiMovieFinishNamed(g, movie, previous + base);
  UiMovieMoveNamedAnimation(movie, previous + base, false);  // UiMovie::UnloopNamed
  UiMovieFinishNamed(g, movie, up);
  UiMovieFinishNamed(g, movie, down);
  if (uint32_t(moved) + 1u > 2) {
    const float y = float(int32_t(uint32_t(row) * 40));
    ChildNode(FindNode(movie, scene, index), 0)->y = y;
  } else if (moved != 0) {
    UiMoviePlayNamed(g, movie, moved < 0 ? up : down, 0, 0, 0, 0);
  }
}

// The same, then the page animated by `animate` and the command ended.
void MoveStickerMenu(Guest& g, TuningScreen* screen, int32_t base, int32_t up, int32_t down,
                     int32_t scene, int32_t index, Guest::Function* animate) {
  MoveStickerCursor(g, screen, base, up, down, scene, index);
  g.Call(animate, screen, 1u);
  FinishCommand(screen->pages);
}

// TuningScreen::Command33: the area menu; for car 0, moving between areas 6 and 7 (not
// available) and the others switches the help line (859 for them, else 826).
void TuningCommand33(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  const MenuCursor* menu = screen->editor_menu;
  const int32_t previous = menu->previous_row;
  const int32_t row = menu->row;
  MoveStickerCursor(g, screen, 6, 16, 17, -1, 3);
  if (screen->unknown_33508 != 0) {
    const bool was_locked = previous == 6 || previous == 7;
    const bool locked = row == 6 || row == 7;
    if (was_locked != locked) {
      UiMovie* movie = FindMovie(kStickerMovie);
      SetHelpLine(g, movie, locked ? 859 : 826);
    }
  }
  AnimateStickerAreas(g, screen, true);  // TuningScreen::AnimateStickerAreas
  FinishCommand(screen->pages);
}

// TuningScreen::Command37: the operation menu (TuningScreen::AnimateStickerOperate).
void TuningCommand37(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  MoveStickerMenu(g, screen, 49, 59, 60, -1, 10, sub_821F5838);
}

// TuningScreen::Command39: the edit menu (TuningScreen::AnimateStickerEditMenu).
void TuningCommand39(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  MoveStickerMenu(g, screen, 92, 102, 103, 11, 1, sub_821F7088);
}

// TuningScreen::Command19: the vinyl editor's layer page: on its first run its animations
// (236, then the layer's on page 0 or 1) restarted, or the command ended at once; the
// help line (811) scrolled from its start.
void TuningCommand19(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 236, 1);
      if (screen->editor_page == 0) {
        Replay(g, movie, screen->editor_slot * 4 + 201, 1);
      } else if (screen->editor_page == 1) {
        Replay(g, movie, screen->editor_slot * 4 + 175, 1);
      }
    }
    screen->unknown_9716 = 0;
  }
  UiMovieRestartTextScroll(g, movie, 2, 0);       // UiMovie::RestartScroll
  SetText(g, movie, 2, 0, 811);
  UiMovieScrollText(g, movie, 2, 0, 1u);
}

// TuningScreen::Command18: the vinyl editor's edit menu: on its first run its animation
// (225 from the layer order page, else 239) restarted, or the command ended at once; the
// cursor at the edit row.
void TuningCommand18(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      const int32_t from = *guest::Element<i32_be>(AddressOf(screen->history),
                                                   uint32_t(screen->history_depth) - 1);
      Replay(g, movie, from == 28 ? 225 : 239, 1);
    }
    screen->unknown_9716 = 0;
  }
  MovieNode* cursor = ChildNode(FindNode(movie, 11, 1), 0);
  cursor->y = float(int32_t(screen->edit_row)) * kRowHeight;
  Replay(g, movie, screen->edit_row + 130, 1);
  LoopNamed(movie, screen->edit_row + 130);
}

// TuningScreen::PlayGroupAnimation: the wheel group's (brand's) tab animation, and 71 for
// groups 10 and 12 on tab row 11.
void PlayGroupAnimation(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kTuningMovie);
  const uint32_t group = uint32_t(int32_t(screen->wheel_brand));
  // The tab animations are SBX's WheelBrands table's (game/tuning_data.h).
  if (group < tuning_addons::BrandCount()) {
    Replay(g, movie, tuning_addons::BrandTabAnimation(group), 1);
  }
  if (screen->unknown_25208 == 11 && (screen->wheel_brand == 10 || screen->wheel_brand == 12)) {
    Replay(g, movie, 71, 1);
  }
}

// TuningScreen::Command8: the wheel page: on its first run its animations (1007, 1011)
// restarted; the arrows (69, 70) looped, the group's tab, the wheel's name and the rows
// shown; ended when asked to.
void TuningCommand8(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 1007, 1);
    Replay(g, movie, 1011, 1);
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  Replay(g, movie, 70, 1);
  LoopNamed(movie, 70);
  Replay(g, movie, 69, 1);
  LoopNamed(movie, 69);
  PlayGroupAnimation(g, screen);
  SetPartName(g, screen);
  game::FillPartRows(g, screen);  // TuningScreen::FillPartRows
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::Command7: the wheel part page (both, front, rear): on its first run its
// animation 964 restarted (or, when the command ends at once, the part's animation and
// 1008 replayed and 1012 played to its end); the cursor at the part; ended when asked to.
void TuningCommand7(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      Replay(g, movie, screen->wheel_part + 415, 1);
      Replay(g, movie, 1008, 1);
      UiMoviePlayNamed(g, movie, 1012, 0, 0, 0, 0);
      UiMovieFinishNamed(g, movie, 1012);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 964, 1);
    }
    screen->unknown_9716 = 0;
  }
  FindNode(movie, 27, 0)->y = float(int32_t(uint32_t(int32_t(screen->wheel_part)) * 40));
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// The sticker editor's slot list redrawn: each slot's image in the list and on the
// car, then its node placed (the edited slot from the edited sticker).
void ShowStickerSlots(Guest& g, TuningScreen* screen) {
  for (int32_t slot = 0; slot < 5; slot++) {
    auto id = [&] {
      const uint32_t area = uint32_t(int32_t(screen->editor_page));
      return uint32_t(*guest::Element<u32_be>(AddressOf(screen->sticker_ids),
                                              area * 5 + uint32_t(slot)));
    };
    game::ShowStickerListImage(g, screen, id(), slot);  // TuningScreen::ShowStickerListImage
    ShowSlotImage(g, screen, id(), slot);
    const uint32_t area = uint32_t(int32_t(screen->editor_page));
    const TuningDecal* placed =
        slot == screen->editor_slot
            ? &screen->decal
            : guest::Element<TuningDecal>(AddressOf(screen->stickers), area * 5 + uint32_t(slot));
    game::PlaceStickerNode(g, screen, id(), slot, placed);  // TuningScreen::PlaceStickerNode
  }
}

// TuningScreen::Command45, 47 and 49: a sticker edit page (move, rotate or scale): its
// animation restarted, or the command ended at once; the slots redrawn and the help line
// set.
void StickerEditPage(Guest& g, TuningScreen* screen, int32_t animation, uint32_t help) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kStickerMovie);
  if (screen->unknown_9720 != 0) {
    screen->unknown_9720 = 0;
    FinishCommand(screen->pages);
  } else {
    Replay(g, movie, animation, 1);
  }
  ShowStickerSlots(g, screen);
  game::SetStickerEditTexts(g, screen);  // TuningScreen::SetStickerEditTexts
  SetHelpLine(g, movie, help);
  SetNodeVisible(movie, 1, 1, 1);
}

// TuningScreen::Command51: the sticker editor's free look: its animation 225 restarted,
// or the command ended at once; the slots' images cleared, the help line set and the
// page's nodes switched.
void TuningCommand51(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kStickerMovie);
  if (screen->unknown_9720 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, 225, 1);
  }
  for (int32_t slot = 0; slot < 5; slot++) {
    ShowSlotImage(g, screen, -1, slot);
  }
  SetHelpLine(g, movie, 846);
  SetNodeTexture(g, movie, 1, 4, 0);
  SetNodeTexture(g, movie, 1, 5, 1);
  SetNodeVisible(movie, 1, 1, 0);
  SetNodeVisible(movie, 1, 10, 1);
  ChildNode(FindNode(movie, -1, 1), 3)->x = kFreeLookX;
}

// TuningScreen::DecalCommand: the vinyl editor opened: on its first run its animation 240
// restarted and the stand sent command 58, or the command ended at once; stand action 7,
// the stand fitted to the garage car and the help line set.
void TuningDecalCommand(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 240, 1);
      GarageStageCommand(g, Stand(), 58u);  // GarageStage::Command
    }
    screen->unknown_9716 = 0;
  }
  screen->stand_action = 7;
  const CarSettings& settings = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->settings;
  FitSelectedCar(g, Stand(), settings.levels[16], settings.levels[17]);
  SetHelpLine(g, movie, 825);
}

// TuningScreen::HighlightItem: the vinyl editor page's three layer rows (nodes 19-21 on
// page 0, 22-24 on page 1) dimmed but row `selected`; with `all` every row lit and the
// screen marked for a refresh.
void HighlightLayerRows(Guest& g, TuningScreen* screen, bool all, int32_t selected) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (all) {
    screen->refresh = 1;
  }
  int32_t first;
  if (screen->editor_page == 0) {
    first = 19;
  } else if (screen->editor_page == 1) {
    first = 22;
  } else {
    return;
  }
  for (int32_t row = 0; row < 3; row++) {
    FindNode(movie, -1, first + row)->alpha = all || row == selected ? 1.0f : 0.0f;
  }
}

// TuningScreen::HighlightSelected: the rows highlighted for the editor's slot.
void HighlightSelectedLayer(Guest& g, TuningScreen* screen, bool all) {
  HighlightLayerRows(g, screen, all, screen->editor_slot);
}

// The vinyl editor page's six image textures (movie 13's 168 on for page 0, 160 on for
// page 1) pointed at the decal images (14 on, 35 on).
void SetVinylPageTextures(UiMovie* movie, TuningScreen* screen) {
  const int32_t page = screen->editor_page;
  if (page == 0 || page == 1) {
    const uint32_t first_texture = page == 0 ? 168 : 160;
    const int first_image = page == 0 ? 14 : 35;
    for (int i = 0; i < 6; i++) {
      MovieTexture* texture =
          At<MovieTexture>(*guest::Element<u32_be>(movie->textures.data, first_texture + i));
      texture->texture = screen->decal_images.images[first_image + i].texture_header;
    }
  }
}

// TuningScreen::Command23: the vinyl editor page's six layer pictures shown (page 0's
// textures 168-173 from images 14-19, page 1's 160-165 from images 35-40); the page's
// animation replayed by unknown_9640 (2: 165 or 160, 1: 164 or 159), which is cleared.
void TuningCommand23(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kVinylMovie);
  const int32_t page = screen->editor_page;
  SetVinylPageTextures(movie, screen);
  int32_t animation = -1;
  if (screen->unknown_9640 == 2) {
    animation = page == 0 ? 165 : page == 1 ? 160 : -1;
  } else if (screen->unknown_9640 == 1) {
    animation = page == 0 ? 164 : page == 1 ? 159 : -1;
  }
  if (animation != -1) {
    Replay(g, movie, animation, 1);
  }
  screen->unknown_9640 = 0;
}

// TuningScreen::PreviewWheels: the garage car's inch-ups set for the wheels the page works
// on (state 16 the screen's, 0 for the stock wheels; state 17 the inch page's), then the
// picked wheel shown on the stand (states 15 to 17) and the second wheels asked for.
void PreviewWheels(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 96);
  CarSetup& setup = reinterpret_cast<Car*>(TuningGarageCar(screen).car)->setup;
  const uint32_t part = uint32_t(screen->wheel_part);  // 0 both, 1 the front, 2 the rear.
  if (screen->state == 16) {
    const bool stock = screen->wheel_brand == 0;
    if (part == 0 || part == 1) {
      setup.front_inch_up = stock ? 0 : int32_t(screen->wheel_inch_up[1]);
    }
    if (part == 0 || part == 2) {
      setup.rear_inch_up = stock ? 0 : int32_t(screen->wheel_inch_up[2]);
    }
  } else if (screen->state == 17) {
    if (part == 0 || part == 1) {
      setup.front_inch_up = screen->picked_inch_up;
    }
    if (part == 0 || part == 2) {
      setup.rear_inch_up = screen->picked_inch_up;
    }
  }
  const int32_t state = screen->state;
  if (state >= 15 && state <= 17) {
    const uint32_t which = uint32_t(screen->wheel_part);
    if (which <= 2) {
      const int32_t number = WheelNumber(uint32_t(screen->wheel_brand), screen->wheel_model);
      TuningScreenPreviewWheel(g, screen, number, which);  // TuningScreen::PreviewWheel
    }
  }
  if (screen->state != 17) {
    screen->second_wheels_step = 1;
  }
}

// TuningScreen::Command42: the sticker order page's position slid one step toward its
// word's slot in the work list (the slots' named animations played), that slot put at the
// new position and its row's node hidden; the command ends when the position doesn't hold
// its own number.
void TuningCommand42(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kStickerMovie);
  for (int32_t named = 182; named < 202; named += 4) {
    UiMovieFinishNamed(g, movie, named - 1);
    UiMovieFinishNamed(g, movie, named);
  }
  const uint32_t order = AddressOf(screen->sticker_order);
  auto order_at = [&](int32_t slot) { return guest::Element<i32_be>(order, uint32_t(slot)); };
  const int32_t slot = screen->order_slot;
  const int32_t target = *order_at(slot);
  if (slot < target) {
    UiMoviePlayNamed(g, movie, target * 4 + 182, 0, 0, 0, 0);
    screen->order_slot = slot + 1;
    UiMoviePlayNamed(g, movie, *order_at(screen->order_slot) * 4 + 181, 0, 0, 0, 0);
    const int32_t now = screen->order_slot;
    *order_at(now - 1) = int32_t(*order_at(now));
  } else if (slot > target) {
    UiMoviePlayNamed(g, movie, target * 4 + 181, 0, 0, 0, 0);
    screen->order_slot = slot - 1;
    UiMoviePlayNamed(g, movie, *order_at(screen->order_slot) * 4 + 182, 0, 0, 0, 0);
    const int32_t now = screen->order_slot;
    *order_at(now + 1) = int32_t(*order_at(now));
  }
  *order_at(screen->order_slot) = target;
  SetNodeVisible(movie, 30, screen->order_slot * 5 + 12, 0);
  const int32_t now = screen->order_slot;
  if (now != *order_at(now)) {
    FinishCommand(screen->pages);
  }
}

// TuningScreen::Command55: an interior page with two cursors: on the first run animation
// 1002 restarted and the first cursor placed at the current choice's row; the second at
// the accessory row and that row's two animations (428 and 489 on) restarted and looped;
// ended when asked to.
void TuningCommand55(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 1002, 0);
    MovieNode* cursor = ChildNode(FindNode(movie, 28, 0), 2);
    cursor->y = float(int32_t(uint32_t(GetCurrentChoice(screen)) * 40));
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  ChildNode(FindNode(movie, 28, 1), 0)->y =
      float(int32_t(uint32_t(int32_t(screen->unknown_33548)) * 40));
  Replay(g, movie, screen->unknown_33548 + 428, 1);
  LoopNamed(movie, screen->unknown_33548 + 428);
  Replay(g, movie, screen->unknown_33548 + 489, 0);
  LoopNamed(movie, screen->unknown_33548 + 489);
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::Command15: the vinyl editor's top page: on its first run the command ends
// at once when asked to, else animations 218, 1 and 153 restarted (1 and 153 looped);
// the cursor at the page's row with its animation looped, and the help line (string 805)
// restarted.
void TuningCommand15(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 218, 1);
      Replay(g, movie, 1, 1);
      LoopNamed(movie, 1);
      Replay(g, movie, 153, 1);
      LoopNamed(movie, 153);
    }
    screen->unknown_9716 = 0;
  }
  FindNode(movie, 3, 0)->y = float(int32_t(screen->editor_page)) * kRowHeight;
  Replay(g, movie, screen->editor_page + 6, 1);
  LoopNamed(movie, screen->editor_page + 6);
  SetHelpLine(g, movie, 805);
}

// TuningScreen::ShowOptionMarks: the vinyl editor's layer marks: all hidden (scenes 28
// and 27, nodes 26 to 31), or on page 0 (scene 28) or 1 (27) the selected layer's: by
// the word at +30756, 0 its node 27 + 2 x slot, 1 both, 2 its node 26 + 2 x slot.
void ShowOptionMarks(Guest& g, TuningScreen* screen, bool show) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (!show) {
    for (int32_t scene : {28, 27}) {
      for (int32_t index = 26; index < 32; index++) {
        SetNodeVisible(movie, scene, index, 0);
      }
    }
    return;
  }
  int32_t scene;
  if (screen->editor_page == 0) {
    scene = 28;
  } else if (screen->editor_page == 1) {
    scene = 27;
  } else {
    return;
  }
  const int32_t marks = screen->order_slot;
  if (marks == 1 || marks == 2) {
    SetNodeVisible(movie, scene, int32_t(uint32_t(screen->editor_slot + 13) << 1), 1);
  }
  if (marks == 0 || marks == 1) {
    SetNodeVisible(movie, scene, int32_t(uint32_t(screen->editor_slot) << 1) + 27, 1);
  }
}

// TuningScreen::ShowDialog: the input pages stopped; in the shop's questions (states 9
// and 11 to 14) the mode's dialog asks question 14, 15, 18, 19 or 16; in state 10 movie
// 19 (a notice, probably) shows string 23 and message 37 is posted; the command ends.
void ShowDialog(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 128);
  screen->pages_enabled = 0;
  switch (int32_t(screen->state)) {
    case 9:
      AskQuestion(g, dispatcher, 14);
      break;
    case 10:
      SetText(g, FindMovie(19), -1, 0, 23);
      QueueMessage(dispatcher, 37);
      break;
    case 11:
      AskQuestion(g, dispatcher, 15);
      break;
    case 12:
      AskQuestion(g, dispatcher, 18);
      break;
    case 13:
      AskQuestion(g, dispatcher, 19);
      break;
    case 14:
      AskQuestion(g, dispatcher, 16);
      break;
  }
  FinishCommand(screen->pages);
}

// TuningScreen::Command11: the light kit group page: on its first run animation 980 played
// and finished with the command ended at once when asked to, else 980 and 1009
// restarted; the cursor at the group's row with its animation looped, and the help line
// (string 643) restarted; ended when asked to.
void TuningCommand11(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      UiMoviePlayNamed(g, movie, 980, 0, 0, 0, 0);
      UiMovieFinishNamed(g, movie, 980);
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 980, 1);
      Replay(g, movie, 1009, 0);
    }
    screen->unknown_9716 = 0;
  }
  FindNode(movie, 36, 0)->y = float(int32_t(uint32_t(screen->light_kit_group) * 40));
  Replay(g, movie, screen->light_kit_group + 887, 1);
  LoopNamed(movie, screen->light_kit_group + 887);
  SetHelpLine(g, movie, 10, 643);
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// A meter slot's stand position: slots 3 and 4 move (from 0 and 1 to 2 and 3) from
// weight level 3 on; -1 for others.
int32_t MeterPosition(const TuningScreen* screen, uint32_t slot) {
  const bool light = screen->parts.body.current >= 3;
  switch (slot) {
    case 0:
      return 6;
    case 1:
      return 5;
    case 2:
      return 4;
    case 3:
      return light ? 2 : 0;
    case 4:
      return light ? 3 : 1;
  }
  return -1;
}

// The meter kind and variant tables ({3, 2, 1, 0} and {2, 1, 0, 4, 3}) built on the
// frame at `at` and 16 bytes on (+80 and +96 unless given) as the originals build them;
// a meter word (kind * 10 + variant) reads them unchecked.
struct MeterTables {
  uint32_t kinds;
  uint32_t variants;

  explicit MeterTables(guest::StackFrame& frame, uint32_t at = 80)
      : kinds(frame.Local(at)), variants(frame.Local(at + 16)) {
    int32_t i = 0;
    for (int32_t kind : {3, 2, 1, 0}) {
      *guest::Element<i32_be>(kinds, uint32_t(i++)) = kind;
    }
    i = 0;
    for (int32_t variant : {2, 1, 0, 4, 3}) {
      *guest::Element<i32_be>(variants, uint32_t(i++)) = variant;
    }
  }

  // GarageStage::SetChoice with the tables' words for `kind` and `variant`.
  void SetChoice(Guest& g, int32_t position, int32_t kind, int32_t variant) const {
    GarageStageSetChoice(g, Stand(), position, *guest::Element<i32_be>(kinds, uint32_t(kind)),
           *guest::Element<i32_be>(variants, uint32_t(variant)));  // GarageStage::SetChoice
  }

  // The meter word at `position`, or the position cleared when it's -1.
  void SetMeter(Guest& g, int32_t position, int32_t meter) const {
    if (meter == -1) {
      GarageStageClearChoice(g, Stand(), position);  // GarageStage::ClearChoice
    } else {
      SetChoice(g, position, meter / 10, meter % 10);
    }
  }
};

// TuningScreen::PreviewInteriorChoices: the five meter slots' choices on the stand (each
// kind * 10 + variant, or cleared when empty; slots 3 and 4 clear the position they
// don't use), then the meter being picked (row and column) at the edited slot's
// position.
void PreviewInteriorChoices(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 208);
  const MeterTables tables(frame);
  int32_t position = 0;
  for (uint32_t slot = 0; slot < 5; slot++) {
    position = MeterPosition(screen, slot);
    if (slot >= 3) {
      const int32_t unused = MeterPosition(screen, slot) ^ 2;  // The other of 0/2 or 1/3.
      GarageStageClearChoice(g, Stand(), unused);  // GarageStage::ClearChoice
    }
    tables.SetMeter(g, position, screen->parts.meter_slots[slot]);
  }
  const int32_t edited = MeterPosition(screen, screen->unknown_33576[0]);
  if (edited != -1) {
    position = edited;
  }
  tables.SetChoice(g, position, screen->unknown_33564, screen->unknown_33572);
}

// TuningScreen::ShowItems: the vinyl editor's layer rows: all six hidden, or the page's
// three shown (page 0 nodes 19 to 21, page 1 nodes 22 to 24) with each layer's mark (the
// page node's child 10 + 4 x layer) and row shown when it holds a saved vinyl, else
// hidden.
void ShowItems(Guest& g, TuningScreen* screen, bool show) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (!show) {
    for (int32_t index = 19; index < 25; index++) {
      SetNodeVisible(movie, -1, index, 0);
    }
    return;
  }
  int32_t first_row;
  int32_t page_node;
  if (screen->editor_page == 0) {
    first_row = 19;
    page_node = 28;
  } else if (screen->editor_page == 1) {
    first_row = 22;
    page_node = 27;
  } else {
    return;
  }
  for (int32_t layer = 0; layer < 3; layer++) {
    SetNodeVisible(movie, -1, first_row + layer, 1);
  }
  const int32_t first = first_row - 19;  // 0 or 3.
  for (int32_t layer = 0; layer < 3; layer++) {
    const uint32_t used = screen->saved_vinyl_ids[first + layer] != -1 ? 1 : 0;
    ChildNode(FindNode(movie, -1, page_node), uint32_t(10 + 4 * layer))->visible = used;
    SetNodeVisible(movie, -1, first_row + layer, used);
  }
}

// The sticker order page's arrows (nodes 47 and 48 + 2 x the position) shown while the
// cursor can move that way, and every slot redrawn in the work list's order.
void ShowOrderSlots(Guest& g, TuningScreen* screen) {
  UiMovie* movie = FindMovie(kStickerMovie);
  const int32_t row = screen->editor_menu->row;
  SetNodeVisible(movie, 30, int32_t(uint32_t(screen->order_slot) << 1) + 47, row > 0 ? 1 : 0);
  SetNodeVisible(movie, 30, int32_t(uint32_t(screen->order_slot + 24) << 1), row < 4 ? 1 : 0);
  const uint32_t order = AddressOf(screen->sticker_order);
  for (int32_t slot = 0; slot < 5; slot++) {
    auto index = [&] {
      return uint32_t(int32_t(screen->editor_page) * 5 +
                      int32_t(*guest::Element<i32_be>(order, uint32_t(slot))));
    };
    const int32_t id = *guest::Element<i32_be>(AddressOf(screen->sticker_ids), index());
    ShowSlotImage(g, screen, id, slot);
    const TuningDecal* placed = guest::Element<TuningDecal>(AddressOf(screen->stickers), index());
    game::PlaceStickerNode(g, screen, id, slot, placed);  // TuningScreen::PlaceStickerNode
    ShowSlotNode(g, screen, id, slot, row);
  }
}

// TuningScreen::Command41: the sticker order page's cursor moved: the old row's animation
// (173 on) stopped and the slots' slides (181 to 198) finished; for a one-row move the
// held slot's and the passed slot's slides played; the arrows and slots redrawn.
void TuningCommand41(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = FindMovie(kStickerMovie);
  const int32_t held = screen->editor_slot;
  const int32_t previous = screen->editor_menu->previous_row;
  const int32_t moved = screen->editor_menu->row - previous;
  const uint32_t order = AddressOf(screen->sticker_order);
  auto order_at = [&](int32_t index) { return guest::Element<i32_be>(order, uint32_t(index)); };
  UiMovieFinishNamed(g, movie, previous + 173);
  UiMovieMoveNamedAnimation(movie, previous + 173, false);  // UiMovie::UnloopNamed
  for (int32_t named = 182; named < 202; named += 4) {
    UiMovieFinishNamed(g, movie, named - 1);
    UiMovieFinishNamed(g, movie, named);
  }
  if (uint32_t(moved) + 1u <= 2 && moved != 0) {
    const int32_t held_named = int32_t(uint32_t(held) << 2) + (moved < 0 ? 181 : 182);
    UiMoviePlayNamed(g, movie, held_named, 0, 0, 0, 0);
    const int32_t passed = int32_t(uint32_t(int32_t(*order_at(previous))) << 2);
    UiMoviePlayNamed(g, movie, passed + (moved < 0 ? 182 : 181), 0, 0, 0, 0);
  }
  ShowOrderSlots(g, screen);
  FinishCommand(screen->pages);
}

// UiMovie::SetNodeText with no argument words (the rest passed as 0).
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string, 0u, 0u, 0u, 0u, 0u);
}

// TuningScreen::RefreshPaint: the paint page's texts: on the first run its two pictures'
// textures set; node 1 of scene 8 hidden; the rows' labels (scene 21 nodes 1 to 5, strings
// 4, 5 and 221 to 229) set and rows 3 and 4's child 4 (a primitive, probably) set to
// texture entry 1.
void RefreshPaint(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    SetNodeTexture(g, movie, 3, 1, 6);
    SetNodeTexture(g, movie, 3, 2, 34);
  }
  SetNodeVisible(movie, 8, 1, 0);
  for (int32_t row = 2; row < 5; row++) {
    MovieNode* node = FindNode(movie, 21, row);
    SetNodeText(g, movie, ChildNode(node, 8), uint32_t(219 + row));
    SetNodeText(g, movie, ChildNode(node, 9), uint32_t(222 + row));
  }
  MovieNode* node = FindNode(movie, 21, 5);
  SetNodeText(g, movie, ChildNode(node, 6), 227);
  SetNodeText(g, movie, ChildNode(ChildNode(node, 4), 0), 228);
  SetNodeText(g, movie, ChildNode(ChildNode(node, 5), 0), 229);
  node = FindNode(movie, 21, 1);
  SetNodeText(g, movie, ChildNode(node, 3), 4);
  SetNodeText(g, movie, ChildNode(node, 4), 5);
  for (int32_t row : {3, 4}) {
    reinterpret_cast<MoviePrimitive*>(ChildNode(FindNode(movie, 21, row), 4))->texture_entry = 1;
  }
}

// TuningScreen::OpenItems: a category's item list opened: on its first run the live
// scene's animation (2 for aero, else 1) restarted, or, when the command is to end at
// once, played and finished with named 1012 (and, outside aero, 1) the same; for aero
// animations 976 and 1013 restarted (1013 looped).
void OpenItems(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  const bool aero = screen->category == 4;
  const int32_t animation = aero ? 2 : 1;
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      UiMoviePlay(g, movie, -1, animation, 0u, 0u, 0u, 0u);
      UiMovieFinish(g, movie, -1, animation);
      UiMoviePlayNamed(g, movie, 1012, 0, 0, 0, 0);
      UiMovieFinishNamed(g, movie, 1012);
      if (!aero) {
        UiMoviePlayNamed(g, movie, 1, 0, 0, 0, 0);
        UiMovieFinishNamed(g, movie, 1);
      }
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      UiMovieFinish(g, movie, -1, animation);
      UiMoviePlay(g, movie, -1, animation, 1u, 0u, 0u, 0u);
    }
    screen->unknown_9716 = 0;
  }
  if (aero) {
    Replay(g, movie, 976, 1);
    Replay(g, movie, 1013, 1);
    LoopNamed(movie, 1013);
  }
}

// TuningScreen::MoveCategory: the category menu after its cursor stepped: a step up or
// down finishes the arrow and the left row's animations (all at once, the cursor placed
// directly, when it wrapped) and loops the new row's (scene 27, the category plus 2);
// otherwise, with the player's buttons not blocked, accept finishes all the rows' and
// arrows' animations, else cancel is read (its answer unused).
void MoveCategory(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  ActionMapperEntry* player = PlayerMapper();
  UiMovie* movie = FindMovie(kTuningMovie);
  auto finish = [&](int32_t index) {
    UiMovieFinish(g, movie, 27, index);
  };
  auto play = [&](int32_t index) {
    UiMoviePlay(g, movie, 27, index, 1u, 0u, 0u, 0u);
  };
  const MenuCursor* cursor = screen->category_menu;
  const int32_t moved = cursor->moved;
  if (moved == -1 || moved == 1) {
    const bool up = moved == -1;
    int32_t left;
    if (cursor->wrapped != 0) {
      finish(12);
      finish(13);
      FindNode(movie, 27, 0)->y = float(int32_t(screen->category)) * kRowHeight;
      left = up ? 8 : 2;
    } else {
      const int32_t arrow = up ? 12 : 13;
      finish(arrow);
      play(arrow);
      left = screen->category + (up ? 3 : 1);
    }
    finish(left);
    finish(screen->category + 2);
    play(screen->category + 2);
    UiMovieLoop(movie, 27, screen->category + 2);
    return;
  }
  if (player->disabled == 1) {
    return;
  }
  if ((g.CallVirtual(player->mapper.get(), ActionMapperSlots::kPressed, uint32_t(kMenuAccept)) & 0xFF) != 0) {
    for (int32_t index = 2; index < 12; index++) {
      finish(index);
    }
    finish(12);
    finish(13);
    return;
  }
  if (player->disabled != 1) {
    g.CallVirtual(player->mapper.get(), ActionMapperSlots::kPressed, uint32_t(kMenuCancel));
  }
}

// The sticker editor's menu reset to rows 0 to `last_row` with the cursor at `row`.
void ResetEditorMenu(TuningScreen* screen, int32_t last_row, int32_t wraps, int32_t row) {
  MenuCursor* menu = screen->editor_menu;
  menu->first_row = 0;
  menu->last_row = last_row;
  menu->wraps = wraps;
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
  menu = screen->editor_menu;
  const int32_t old_row = menu->row;
  menu->row = row;
  menu->previous_row = old_row;
}

// TuningScreen::Command40: the sticker order page opened: its menu reset with the cursor
// at the held position; its animation 221 restarted, or the command ended at once; the
// held slot's animation restarted and its row's node shown; the list images, node 1,
// the arrows and slots redrawn.
void TuningCommand40(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 4, 0, screen->order_slot);
  if (screen->unknown_9720 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, 221, 1);
  }
  Replay(g, movie, int32_t(uint32_t(screen->order_slot) << 2) + 179, 1);
  SetNodeVisible(movie, 30, screen->order_slot * 5 + 12, 1);
  for (int32_t slot = 0; slot < 5; slot++) {
    const uint32_t index = uint32_t(int32_t(screen->editor_page) * 5 + slot);
    const int32_t id = *guest::Element<i32_be>(AddressOf(screen->sticker_ids), index);
    game::ShowStickerListImage(g, screen, id, slot);  // TuningScreen::ShowStickerListImage
  }
  SetNodeVisible(movie, 1, 1, 1);
  ShowOrderSlots(g, screen);
}

namespace {

// The brand list's names as the original lays them on its frame at +96 (one
// word a stock brand: 377, then 1184 plus the brand; SBX's WheelBrands
// table's), its address returned.
uint32_t WriteBrandNames(const guest::StackFrame& frame) {
  const uint32_t names = frame.Local(96);
  const uint32_t stock = std::min<uint32_t>(tuning_data::StockBrandCount(), 17);
  for (uint32_t brand = 0; brand < stock; brand++) {
    *guest::Element<i32_be>(names, brand) = tuning_data::Brand(brand).name;
  }
  return names;
}

// A row's name: a stock brand's from the frame (read unchecked, as the
// original), an addon brand's its own.
uint32_t BrandNameAt(uint32_t names, uint32_t index) {
  if (index >= 17 && index < tuning_addons::BrandCount()) {
    return tuning_addons::BrandName(index);
  }
  return uint32_t(int32_t(*guest::Element<i32_be>(names, index)));
}

}  // namespace

// TuningScreen::SetStateTexts: the wheel pages' texts. State 15 (parts): on the first run
// its two pictures' textures set; help line 638. State 16 (brands): once animations 1007
// and 62 have stopped, outside the first run, the list's ten rows hidden and the first
// four shown with their brand names (377, then 1184 plus the brand, from a table on the
// frame read unchecked); the arrows (nodes 26 and 27) shown but at the list's ends; help
// line 785. State 17 (inches): help line 786 plus the picked inch-up; node 17 shown but
// for the stock wheels.
void SetStateTexts(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 224);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto stopped = [&](int32_t named) {
    g.ctx.f1.f64 = UiMovieNamedAnimationTime(movie, named);  // UiMovie::NamedAnimationTime
    return g.ctx.f1.f64 == -1.0;
  };
  switch (int32_t(screen->state)) {
    case 15:
      if (screen->unknown_9716 != 0) {
        SetNodeTexture(g, movie, 3, 1, 6);
        SetNodeTexture(g, movie, 3, 2, 30);
      }
      SetHelpLine(g, movie, 10, 638);
      break;
    case 16: {
      if (stopped(1007) && stopped(62) && screen->unknown_9716 == 0) {
        for (uint32_t row = 0; row < 10; row++) {
          ChildNode(FindNode(movie, 1, 9), 5 + row)->visible = 0;
        }
        const uint32_t names = WriteBrandNames(frame);
        for (int32_t row = 0; row < 4; row++) {
          MovieNode* node = ChildNode(FindNode(movie, 1, 9), uint32_t(5 + row));
          node->visible = 1;
          const uint32_t index = uint32_t(screen->wheel_brand - screen->brand_list_offset + row);
          SetNodeText(g, movie, node, BrandNameAt(names, index));
        }
      }
      FindNode(movie, 1, 26)->visible = 1;
      FindNode(movie, 1, 27)->visible = 1;
      if (screen->wheel_brand == 0) {
        FindNode(movie, 1, 26)->visible = 0;
      } else if (uint32_t(int32_t(screen->wheel_brand)) == tuning_addons::BrandCount() - 1) {
        FindNode(movie, 1, 27)->visible = 0;
      }
      SetHelpLine(g, movie, 10, 785);
      break;
    }
    case 17:
      SetHelpLine(g, movie, 10, uint32_t(screen->picked_inch_up + 786));
      SetNodeVisible(movie, -1, 17, screen->wheel_brand != 0 ? 1 : 0);
      break;
  }
}

// TuningScreen::Command32: the sticker editor's area menu opened: its menu reset with the
// cursor at the area; back from the order page (42) the slot's slide restarted, else
// animation 205, when the command is to end at once; otherwise animations 203, 1 and 153
// restarted (1 and 153 looped) and the busy icon set up (movie 14, 155, 154, 156); the
// cursor placed, the slots' nodes hidden, the areas' names (276 to 283) and the player's
// name set, the help line (859 on car 0's areas 6 and 7, else 826), node 1 shown and the
// areas animated.
void TuningCommand32(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 7, 1, screen->editor_page);
  if (screen->unknown_9720 != 0) {
    if (screen->pages->unknown_8 == 42) {
      Replay(g, movie, int32_t(uint32_t(screen->order_slot + 45) << 2), 1);
    } else {
      Replay(g, movie, 205, 1);
    }
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, 203, 1);
    Replay(g, movie, 1, 1);
    LoopNamed(movie, 1);
    Replay(g, movie, 153, 1);
    LoopNamed(movie, 153);
    screen->busy_icon[0] = 0;
    screen->busy_icon[1] = kStickerMovie;
    screen->busy_icon[2] = 155;
    screen->busy_icon[3] = 154;
    screen->busy_icon[4] = 156;
  }
  MovieNode* cursor = ChildNode(FindNode(movie, -1, 3), 0);
  cursor->y = float(int32_t(uint32_t(screen->editor_page) * 40));
  for (int32_t index = 12; index < 37; index += 5) {
    SetNodeVisible(movie, 30, index, 0);
  }
  for (uint32_t child = 5; child < 13; child++) {
    SetText(g, movie, 3, child, 271 + child);
  }
  UiMovieSetChildNameText(g, movie, 0, 6, AddressOf(&screen->save_copy));
  UiMovieRestartTextScroll(g, movie, 2, 0);                      // UiMovie::RestartScroll
  const int32_t area = screen->editor_menu->row;
  const bool locked = screen->unknown_33508 != 0 && area >= 6 && area <= 7;
  SetText(g, movie, 2, 0, locked ? 859 : 826);
  UiMovieScrollText(g, movie, 2, 0, 1u);
  SetNodeVisible(movie, 1, 1, 1);
  AnimateStickerAreas(g, screen, true);  // TuningScreen::AnimateStickerAreas
  screen->unknown_9716 = 0;
}

// TuningScreen::Command43: the sticker picker opened: the menu reset to the 199 images
// with the cursor at the picked one, stepping by left and right; its animation (218
// back from the slot menu, 39, else 208) restarted, or the command ended at once; the
// slot's animation and 160 and 159 restarted (those two looped); the slots' nodes
// hidden, the list images set and the other slots' images placed; help line 833, node 1
// shown and the picker drawn.
void TuningCommand43(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 198, 1, int32_t(screen->picked_image));
  MenuCursor* menu = screen->editor_menu;
  menu->up_down_locked = 1;
  menu->left_right_step_rows = 1;
  menu->shoulders_step_rows = 0;
  if (screen->unknown_9720 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, screen->pages->unknown_8 == 39 ? 218 : 208, 1);
  }
  Replay(g, movie, screen->editor_slot + 173, 1);
  Replay(g, movie, 160, 1);
  LoopNamed(movie, 160);
  Replay(g, movie, 159, 1);
  LoopNamed(movie, 159);
  for (int32_t index = 12; index < 37; index += 5) {
    SetNodeVisible(movie, 30, index, 0);
  }
  for (int32_t slot = 0; slot < 5; slot++) {
    auto index = [&] { return uint32_t(int32_t(screen->editor_page) * 5 + slot); };
    auto id = [&] { return int32_t(*guest::Element<i32_be>(AddressOf(screen->sticker_ids), index())); };
    game::ShowStickerListImage(g, screen, id(), slot);  // TuningScreen::ShowStickerListImage
    if (screen->editor_slot != slot) {
      ShowSlotImage(g, screen, id(), slot);
      const TuningDecal* placed = guest::Element<TuningDecal>(AddressOf(screen->stickers), index());
      game::PlaceStickerNode(g, screen, id(), slot, placed);  // TuningScreen::PlaceStickerNode
    }
  }
  SetHelpLine(g, movie, 833);
  SetNodeVisible(movie, 1, 1, 1);
  ShowStickerPicker(g, screen, 1u);  // TuningScreen::ShowStickerPicker
}

// TuningScreen::ShowTireMarks: the tire page's marks (scene 30's front and 33's rear
// node): child 2 of the front shown; on the tire item (category 3) in states 5 and 8 to
// 11, child 1 of each shown where the front and rear tires differ (item 0), else hidden;
// otherwise all hidden. Then in states 8 to 11 the level list's marks: on item 0 the
// front's hidden, the rear's child 2 on the front tire's level and its child 1 on the rear
// tire's level where the two differ; on items 1 and 2 the rear's child 2 on the current
// choice.
void ShowTireMarks(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto mark = [&](int32_t scene, uint32_t child) {
    return ChildNode(FindNode(movie, scene, 0), child);
  };
  const TuningTireItem& front = screen->parts.tires[0];
  const TuningTireItem& rear = screen->parts.tires[1];
  auto tires_differ = [&] {
    return !(front.unknown_64 == rear.unknown_64 && front.current == rear.current);
  };
  mark(30, 2)->visible = 1;
  const int32_t state = screen->state;
  const bool tire_states = state == 8 || state == 9 || state == 10 || state == 11;
  if ((state == 5 || tire_states) && screen->category == 3) {
    if (screen->item == 0) {
      mark(30, 1)->visible = front.current == rear.current ? 0 : 1;
      mark(33, 1)->visible = tires_differ() ? 1 : 0;
    } else {
      mark(30, 1)->visible = 0;
      mark(33, 1)->visible = 0;
    }
  } else {
    HideTireMarks(g);
  }
  const int32_t now = screen->state;
  if (!(now == 8 || now == 9 || now == 10 || now == 11) || screen->category != 3) {
    return;
  }
  if (screen->item == 0) {
    MovieNode* node = FindNode(movie, 30, 0);
    ChildNode(node, 2)->visible = 0;
    ChildNode(node, 1)->visible = 0;
  }
  const uint32_t item = screen->item;
  if (item == 0) {
    mark(33, 2)->visible = int32_t(screen->level) == front.current ? 1 : 0;
    MovieNode* rear_mark = mark(33, 1);
    rear_mark->visible = int32_t(screen->level) == rear.current && tires_differ() ? 1 : 0;
  } else if (item == 1 || item == 2) {
    MovieNode* node = mark(33, 2);
    node->visible = int32_t(screen->level) == GetCurrentChoice(screen) ? 1 : 0;
  }
}

// TuningScreen::Command22: the vinyl editor's image page: on its first run its animation
// (233 for an empty layer, else 223) restarted, or the command ended at once; the page's
// arrows (167 and 166, or 162 and 161) restarted and looped, its image textures set and
// help line 812.
void TuningCommand22(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      const uint32_t layer = uint32_t(screen->editor_page * 3 + screen->editor_slot);
      const bool empty = *guest::Element<i32_be>(AddressOf(screen->saved_vinyl_ids), layer) == -1;
      Replay(g, movie, empty ? 233 : 223, 1);
    }
    screen->unknown_9716 = 0;
  }
  int32_t arrows = -1;
  if (screen->editor_page == 0) {
    arrows = 166;
  } else if (screen->editor_page == 1) {
    arrows = 161;
  }
  if (arrows != -1) {
    Replay(g, movie, arrows + 1, 1);
    LoopNamed(movie, arrows + 1);
    Replay(g, movie, arrows, 1);
    LoopNamed(movie, arrows);
  }
  SetVinylPageTextures(movie, screen);
  SetHelpLine(g, movie, 812);
}

// The area's five slots redrawn as placed (the list image, the slot image and its node).
void ShowStickerAreaSlots(Guest& g, TuningScreen* screen) {
  for (int32_t slot = 0; slot < 5; slot++) {
    auto index = [&] { return uint32_t(int32_t(screen->editor_page) * 5 + slot); };
    auto id = [&] { return int32_t(*guest::Element<i32_be>(AddressOf(screen->sticker_ids), index())); };
    game::ShowStickerListImage(g, screen, id(), slot);  // TuningScreen::ShowStickerListImage
    ShowSlotImage(g, screen, id(), slot);
    const TuningDecal* placed = guest::Element<TuningDecal>(AddressOf(screen->stickers), index());
    game::PlaceStickerNode(g, screen, id(), slot, placed);  // TuningScreen::PlaceStickerNode
  }
}

// TuningScreen::Command36: the sticker operation menu opened: the menu reset to its four
// operations with the cursor at the slot's; back from the edit (41), order (42) or image
// (43) page that page's closing played when the command is to end at once, else
// animation 206 restarted; the slot's animation restarted, the cursor placed, the slots'
// nodes hidden and every slot's images placed, the operations' names (337 to 340), node
// 1 shown and the menu animated.
void TuningCommand36(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 3, 1, screen->editor_operation);
  if (screen->unknown_9720 != 0) {
    switch (int32_t(screen->pages->unknown_8)) {
      case 41:
        Replay(g, movie, 211, 1);
        break;
      case 42:
        Replay(g, movie, 223, 0);
        Replay(g, movie, int32_t(uint32_t(screen->order_slot + 45) << 2), 1);
        break;
      case 43:
        Replay(g, movie, 209, 0);
        break;
    }
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, 206, 1);
  }
  Replay(g, movie, screen->editor_slot + 173, 1);
  MovieNode* cursor = ChildNode(FindNode(movie, -1, 10), 0);
  cursor->y = float(int32_t(uint32_t(screen->editor_operation) * 40));
  for (int32_t index = 12; index < 37; index += 5) {
    SetNodeVisible(movie, 30, index, 0);
  }
  ShowStickerAreaSlots(g, screen);
  for (uint32_t child = 5; child < 9; child++) {
    SetText(g, movie, 10, child, 332 + child);
  }
  SetNodeVisible(movie, 1, 1, 1);
  game::AnimateStickerOperate(g, screen, true);  // TuningScreen::AnimateStickerOperate
}

// TuningScreen::Command14: the light kit's kind 1 page: on its first run animations 987
// and 320 restarted and the bar's marker made clear; the bar's two ends placed at the
// color (0 to 360 over 480), the choice's number shown (string 451), the row's animation
// (and on the color rows the value's) restarted and looped, the bar redrawn; ended when
// asked to.
void TuningCommand14(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 987, 1);
    Replay(g, movie, 320, 1);
    ChildNode(FindNode(movie, 24, 1), 1)->alpha = kZero;
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  auto bar_x = [&] {
    return float(float(int32_t(screen->light_kit_b[1])) * kBarWidth) * kLightKitScale;
  };
  MovieNode* bar = FindNode(movie, 24, 3);
  ChildNode(bar, 6)->x = bar_x();
  ChildNode(bar, 7)->x = bar_x();
  UiMovieSetNodeText(g, movie, FindNode(movie, 24, 14), 451,
         uint32_t(screen->light_kit_b[0] + 1), 0u, 0u, 0u, 0u);  // UiMovie::SetNodeText
  auto loop = [&](int32_t named) {
    Replay(g, movie, named, 1);
    LoopNamed(movie, named);
  };
  switch (uint32_t(screen->light_kit_b_row)) {
    case 0:
      loop(384);
      break;
    case 1:
      loop(385);
      break;
    case 2:
      loop(386);
      loop(screen->light_kit_b[2] + 366);
      break;
    case 3:
      loop(screen->unknown_30560[0] + 309);
      break;
  }
  SetLightKind1Bar(screen);  // TuningScreen::SetLightKind1Bar
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::LayOutItems: outside states 26, 29 to 31 and 34, the vinyl editor page's
// three saved layers placed on their nodes (page 0 nodes 19 to 21, page 1 22 to 24): the
// position through the page's layout from its origin (824, 224 or 712, 264), the pivot
// at the picture's center, the angle, the scale and the flip.
void LayOutItems(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 192);
  UiMovie* movie = FindMovie(kVinylMovie);
  const int32_t state = screen->state;
  if (state == 26 || state == 29 || state == 30 || state == 31 || state == 34) {
    return;
  }
  int32_t first_node;
  int32_t first_layer;
  float origin_x;
  float origin_y;
  if (screen->editor_page == 0) {
    first_node = 19;
    first_layer = 0;
    origin_x = 824.0f;  // 0x8200C7AC
    origin_y = 224.0f;  // 0x8200C7A8
  } else if (screen->editor_page == 1) {
    first_node = 22;
    first_layer = 3;
    origin_x = 712.0f;  // 0x8200C7A4
    origin_y = 264.0f;  // 0x8200C7A0
  } else {
    return;
  }
  const TuningLayout& layout = screen->layouts[first_layer / 3];
  // A fused multiply-add, then an add, each rounded once.
  auto place = [&](int32_t value, int32_t start, float origin) {
    const float scaled = float(std::fma(double(float(value)), double(float(layout.position_scale)),
                                        double(float(start))));
    return float(double(scaled) + double(origin));
  };
  for (int32_t i = 0; i < 3; i++) {
    MoviePicture* picture = reinterpret_cast<MoviePicture*>(FindNode(movie, -1, first_node + i));
    MovieNode* node = FindNode(movie, -1, first_node + i);
    const TuningDecal& layer = screen->saved_vinyls[first_layer + i];
    node->x = place(layer.x, layout.x, origin_x);
    node->y = place(layer.y, layout.y, origin_y);
    node->pivot_x = TruncateToInt32(float(picture->width) * 0.5f);
    node->pivot_y = TruncateToInt32(float(picture->height) * 0.5f);
    node->rotation = float(layer.angle);
    node->scale_x = float(layout.size_scale) * float(layer.scale);
    node->scale_y = float(layout.size_scale) * float(layer.scale);
    picture->flip_x = layer.flip != 0 ? 1 : 0;
  }
}

// GarageStage::SetDecalA or SetDecalB (`which` 0 or 1) for vinyl layer `layer`: the image
// id, the flip, then f1 to f4 the position, the angle and the scale.
void SetStandVinyl(Guest& g, int which, int32_t layer, uint32_t id, uint32_t flip, float x,
                   float y, float angle, float scale) {
  g.ctx.f1.f64 = double(x);
  g.ctx.f2.f64 = double(y);
  g.ctx.f3.f64 = double(angle);
  g.ctx.f4.f64 = double(scale);
  g.Call(which == 0 ? sub_82177868 : sub_82177928, Stand(), layer, id, flip);
}

// The same from an editor decal, its angle turned to radians.
void SetStandVinyl(Guest& g, int which, int32_t layer, uint32_t id, const TuningDecal& decal) {
  SetStandVinyl(g, which, layer, id, decal.flip, float(int32_t(decal.x)), float(int32_t(decal.y)),
                float(decal.angle) * kDegreesToRadians, float(decal.scale));
}

// TuningScreen::ApplyDecals: the stand action asked for, then none: 5 and 8 clear both
// pages' three vinyl layers, 7 sets them from the saved layers (the edited layer from the
// decal being edited), each then reloading the decals; 6 refits the stand to the garage
// car rebuilt on the frame.
void ApplyDecals(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 4112);
  switch (int32_t(screen->stand_action)) {
    case 5:
    case 8:
      for (int32_t layer = 0; layer < 3; layer++) {
        for (int which = 0; which < 2; which++) {
          SetStandVinyl(g, which, layer, uint32_t(-1), 0, kZero, kZero, kZero, kZero);
        }
      }
      GarageStageReloadDecals(g, Stand());  // GarageStage::ReloadDecals
      break;
    case 6: {
      SavedCar& saved = TuningGarageCar(screen);
      Car* car = At<Car>(frame.Local(144));
      race_setup::InitCar(g, car);
      renderer::Memcpy(g, AddressOf(car), AddressOf(&saved), SavedCar::kCarBytes);  // memcpy
      car->unknown_3888 = car->unknown_3888 | 1;
      RefreshCar(g, *car);
      const int32_t id = int16_t(uint16_t(reinterpret_cast<Car*>(saved.car)->unknown_0));
      GarageStageSetCar(g, Stand(), AddressOf(car), id);  // GarageStage::SetCar
      break;
    }
    case 7:
      for (int32_t layer = 0; layer < 3; layer++) {
        const TuningDecal* layers = screen->saved_vinyls;
        const i32_be* ids = screen->saved_vinyl_ids;
        SetStandVinyl(g, 0, layer, uint32_t(ids[layer]), layers[layer]);
        SetStandVinyl(g, 1, layer, uint32_t(ids[3 + layer]), layers[3 + layer]);
        if (layer == screen->editor_slot) {
          const int page = screen->editor_page != 0 ? 1 : 0;
          SetStandVinyl(g, page, layer, uint32_t(ids[page * 3 + layer]), screen->decal);
        }
      }
      GarageStageReloadDecals(g, Stand());  // GarageStage::ReloadDecals
      break;
  }
  screen->stand_action = -1;
}

// TuningScreen::UpdateListDots: the wheel list's 38 dots (scene 1 node 6's children): all
// hidden and set to the list's base texture (by its last index: 0 to 2 texture 3, 3 and
// 4 texture 2, 6 and 7 texture 1, else 0), the list's own shown, then a window of 3, 5
// or 7 dots about the model (wrapping around the list) brightened toward it (texture 4
// at the model).
void UpdateListDots(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto dot = [&](int32_t index) {
    return reinterpret_cast<MoviePicture*>(ChildNode(FindNode(movie, 1, 6), uint32_t(index)));
  };
  auto in = [](int32_t value, int32_t low, int32_t high) { return value >= low && value <= high; };
  for (int32_t index = 0; index < 38; index++) {
    MovieNode* group = FindNode(movie, 1, 6);
    MovieNode* node = ChildNode(group, uint32_t(index));
    MoviePicture* picture = reinterpret_cast<MoviePicture*>(ChildNode(group, uint32_t(index)));
    node->visible = 0;
    const int32_t last = screen->wheel_last_model;
    picture->texture_entry = in(last, 0, 2) ? 3 : in(last, 3, 4) ? 2 : in(last, 6, 7) ? 1 : 0;
  }
  if (screen->wheel_last_model + 1 > 38) {
    // More models than dots (addon wheels): all 38 shown, standing for the
    // list in proportion, a window of 7 about the model's dot.
    const int32_t count = screen->wheel_last_model + 1;
    const int32_t at = int32_t(int64_t(int32_t(screen->wheel_model)) * 38 / count);
    for (int32_t index = 0; index < 38; index++) {
      dot(index)->node.visible = 1;
    }
    for (int32_t k = -3; k <= 3; k++) {
      dot((at + k + 38) % 38)->texture_entry = uint32_t(4 - std::abs(k));
    }
    return;
  }
  for (int32_t index = 0; index < screen->wheel_last_model + 1; index++) {
    dot(index)->node.visible = 1;
  }
  const int32_t last = screen->wheel_last_model;
  if (in(last, 0, 2)) {
    MovieNode* group = FindNode(movie, 1, 6);
    reinterpret_cast<MoviePicture*>(ChildNode(group, uint32_t(int32_t(screen->wheel_model))))
        ->texture_entry = 4;
    return;
  }
  const int32_t half = in(last, 3, 4) ? 1 : in(last, 6, 7) ? 2 : 3;
  for (int32_t k = 0; k <= 2 * half; k++) {
    MovieNode* group = FindNode(movie, 1, 6);
    const uint32_t model = uint32_t(int32_t(screen->wheel_model));
    const uint32_t count = uint32_t(int32_t(screen->wheel_last_model)) + 1;
    int32_t index = int32_t(model + uint32_t(k - half));
    if (index >= int32_t(count)) {
      index = int32_t(model - count + uint32_t(k - half));
    } else if (index < 0) {
      index = int32_t(model + count + uint32_t(k - half));
    }
    reinterpret_cast<MoviePicture*>(ChildNode(group, uint32_t(index)))->texture_entry =
        uint32_t(4 - std::abs(k - half));
  }
}

// TuningScreen::UpdateItems: the vinyl editor's hold buttons. On the layer order page (27)
// and the layer page (28) holding solo shows the selected layer alone (its row
// highlighted) and letting go shows all again; on the layer page the saved layers are
// laid out and, unless preview is held, the edited layer put back at the page's origin
// unturned, at the layout's scale and unflipped.
void UpdateItems(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  ActionMapperEntry* player = PlayerMapper();
  UiMovie* movie = FindMovie(kVinylMovie);
  const int32_t state = screen->state;
  if (state != 27 && state != 28) {
    return;
  }
  bool all;
  bool highlight = true;
  if (MapperReads(g, player, ActionMapperSlots::kHeld, kSoloHold)) {
    all = false;
  } else if (MapperReads(g, player, ActionMapperSlots::kReleased, kSoloHold)) {
    all = true;
  } else {
    highlight = false;
  }
  if (state == 27) {
    if (highlight) {
      HighlightLayerRows(g, screen, all, screen->order_slot);
    }
    return;
  }
  if (highlight) {
    HighlightSelectedLayer(g, screen, all);
  }
  if (MapperReads(g, player, ActionMapperSlots::kHeld, kPreviewHold)) {
    LayOutItems(g, screen);
    return;
  }
  LayOutItems(g, screen);
  int32_t first_node;
  float origin_x;
  float origin_y;
  if (screen->editor_page == 0) {
    first_node = 19;
    origin_x = 824.0f;  // 0x8200C7AC
    origin_y = 224.0f;  // 0x8200C7A8
  } else if (screen->editor_page == 1) {
    first_node = 22;
    origin_x = 712.0f;  // 0x8200C7A4
    origin_y = 264.0f;  // 0x8200C7A0
  } else {
    return;
  }
  const TuningLayout& layout = screen->layouts[first_node == 19 ? 0 : 1];
  auto place = [&](int32_t start, float origin) {
    const float scaled =
        float(std::fma(double(float(layout.position_scale)), double(kZero), double(float(start))));
    return float(double(scaled) + double(origin));
  };
  MoviePicture* picture =
      reinterpret_cast<MoviePicture*>(FindNode(movie, -1, screen->editor_slot + first_node));
  MovieNode* node = FindNode(movie, -1, screen->editor_slot + first_node);
  node->x = place(layout.x, origin_x);
  node->y = place(layout.y, origin_y);
  node->pivot_x = TruncateToInt32(float(picture->width) * 0.5f);
  node->rotation = kZero;
  node->pivot_y = TruncateToInt32(float(picture->height) * 0.5f);
  node->scale_x = float(layout.size_scale);
  node->scale_y = float(layout.size_scale);
  picture->flip_x = 0;
}

// StickerSlotRows (.rdata): the sticker slot menu's rows (scene 30 nodes 2 to
// 6) at their places.
struct StickerSlotRow {
  f32_be x, y;
};
GUEST_SIZE(StickerSlotRow, 8);
constexpr uint32_t kStickerSlotRows = 0x8200C248;
constexpr float kSlotRowShift = 64.0f;  // 0x82006788: the held slot's row, to the left.

// TuningScreen::Command34: the sticker slot menu opened: the menu reset to the five slots
// and the buttons (5) with the cursor at the slot; when the command is to end at once the
// closing of the page it came back from played (220 edit, 219 image, 207 others; from the
// order page the rows put back in place, 222 and the slot's slide), else animations 204
// and 43 restarted; the slots' nodes hidden and every slot's images placed, the buttons'
// texts, help line 827, node 1 hidden and the slots animated.
void TuningCommand34(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 5, 1, std::min(int32_t(screen->editor_slot), 5));
  if (screen->unknown_9720 != 0) {
    switch (int32_t(screen->pages->unknown_8)) {
      case 41:
        Replay(g, movie, 220, 1);
        break;
      case 43:
        Replay(g, movie, 219, 1);
        break;
      case 42:
        for (int32_t row = 0; row < 5; row++) {
          MovieNode* node = FindNode(movie, 30, row + 2);
          const StickerSlotRow& place = *guest::Element<StickerSlotRow>(kStickerSlotRows, uint32_t(row));
          node->x = float(place.x);
          node->y = float(place.y);
          if (row == screen->editor_slot) {
            node->x = float(node->x) - kSlotRowShift;
          }
        }
        Replay(g, movie, 222, 0);
        Replay(g, movie, int32_t(uint32_t(screen->order_slot + 45) << 2), 1);
        break;
      default:
        Replay(g, movie, 207, 1);
        break;
    }
    screen->unknown_9720 = 0;
  } else {
    Replay(g, movie, 204, 1);
    Replay(g, movie, 43, 1);
  }
  for (int32_t index = 12; index < 37; index += 5) {
    SetNodeVisible(movie, 30, index, 0);
  }
  ShowStickerAreaSlots(g, screen);
  SetText(g, movie, 9, 4, 4);
  SetText(g, movie, 9, 5, 5);
  SetHelpLine(g, movie, 827);
  SetNodeVisible(movie, 1, 1, 0);
  AnimateStickerSlots(g, screen, 1u);
}

// TuningScreen::Command38: the sticker edit menu opened: the menu reset to its six rows
// with the cursor at the edit row; the closing of the page it came back from played
// (when the command is to end at once: 213 from the edit pages, 226 from free look;
// else 224 from the operation menu, 210 from the picker); the slot's animation restarted,
// the slots redrawn, the cursor placed, the slots' nodes hidden, the rows' texts (457 to
// 460, 462) and buttons' set, the page's textures, nodes 1 and 10 hidden and the menu
// animated.
void TuningCommand38(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kStickerMovie);
  ResetEditorMenu(screen, 5, 1, screen->edit_row);
  const int32_t from = screen->pages->unknown_8;
  int32_t closing = -1;
  if (screen->unknown_9720 != 0) {
    if (from == 44 || from == 45 || from == 46) {
      closing = 213;
    } else if (from == 49) {
      closing = 226;
    }
  } else if (from == 40) {
    closing = 224;
  } else if (from == 43) {
    closing = 210;
  }
  if (closing != -1) {
    Replay(g, movie, closing, 1);
  }
  if (screen->unknown_9720 != 0) {
    screen->unknown_9720 = 0;
  }
  Replay(g, movie, screen->editor_slot + 173, 1);
  ShowStickerSlots(g, screen);
  MovieNode* cursor = ChildNode(FindNode(movie, 11, 1), 0);
  cursor->y = float(int32_t(uint32_t(screen->edit_row) * 40));
  for (int32_t index = 12; index < 37; index += 5) {
    SetNodeVisible(movie, 30, index, 0);
  }
  MovieNode* rows = FindNode(movie, 11, 1);
  for (uint32_t row = 0; row < 4; row++) {
    SetNodeText(g, movie, ChildNode(rows, 5 + row), 457 + row);
  }
  SetNodeText(g, movie, ChildNode(rows, 9), 462);
  MovieNode* buttons = FindNode(movie, 11, 0);
  SetNodeText(g, movie, ChildNode(buttons, 4), 4);
  SetNodeText(g, movie, ChildNode(buttons, 5), 5);
  SetNodeTexture(g, movie, 1, 4, 0);
  SetNodeTexture(g, movie, 1, 5, 0);
  SetNodeTexture(g, movie, 1, 6, 1);
  SetNodeTexture(g, movie, 1, 7, 1);
  SetNodeVisible(movie, 1, 1, 0);
  SetNodeVisible(movie, 1, 10, 0);
  AnimateStickerEditMenu(g, screen, true);  // TuningScreen::AnimateStickerEditMenu
}

// TuningScreen::Command5: the pages that pick by the option cursor (bonnet_choice): power
// train item 3, aero item 4 and interior item 0. On the first run the live scene's
// animation (28, 32 or 36) restarted, the cursor placed (aero: its first cursor at the
// current choice, shown on the type the car has); then the cursor at the row and the
// row's animations (734, 571 and 632, or 771 on) restarted and looped; ended when asked
// to.
void TuningCommand5(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto first_run = [&](int32_t animation) {
    UiMovieFinish(g, movie, -1, animation);
    UiMoviePlay(g, movie, -1, animation, 0u, 0u, 0u, 0u);
  };
  auto row_y = [&](int32_t row) { return float(row) * kRowHeight; };
  auto loop = [&](int32_t named, uint32_t with_next) {
    Replay(g, movie, named, with_next);
    LoopNamed(movie, named);
  };
  const int32_t category = screen->category;
  if (category == 1 && screen->item == 3) {
    if (screen->unknown_9716 != 0) {
      first_run(28);
      if (screen->unknown_9720 != 0) {
        screen->unknown_9720 = 0;
      }
      screen->unknown_9716 = 0;
    }
    FindNode(movie, 32, 1)->y = row_y(screen->bonnet_choice);
    loop(screen->bonnet_choice + 734, 1);
  } else if (category == 4 && screen->item == 4) {
    if (screen->unknown_9716 != 0) {
      first_run(32);
      MovieNode* cursor = ChildNode(FindNode(movie, 30, 0), 2);
      cursor->y = row_y(GetCurrentChoice(screen));
      cursor->visible = screen->parts.unknown_36368 == int32_t(screen->type) ? 1 : 0;
      if (screen->unknown_9720 != 0) {
        screen->unknown_9720 = 0;
      }
      screen->unknown_9716 = 0;
    }
    ChildNode(FindNode(movie, 30, 1), 0)->y = row_y(screen->bonnet_choice);
    loop(screen->bonnet_choice + 571, 1);
    loop(screen->bonnet_choice + 632, 0);
  } else if (category == 6 && screen->item == 0) {
    if (screen->unknown_9716 != 0) {
      first_run(36);
      FindNode(movie, 32, 1)->y = row_y(screen->bonnet_choice);
      if (screen->unknown_9720 != 0) {
        screen->unknown_9720 = 0;
      }
      screen->unknown_9716 = 0;
    }
    loop(screen->bonnet_choice + 771, 1);
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// GarageStage::SetSticker for slot `slot` of `area`: the position (four floats at
// `position` on the frame) in r8 and r9 as the game passes them, the size copied to the
// caller's parameter area (+96) where the stand reads it.
void SetStandSticker(Guest& g, guest::StackFrame& frame, uint32_t position, uint32_t size,
                     int32_t area, int32_t slot, uint32_t id, uint32_t flag, float angle) {
  renderer::Memcpy(g, frame.Local(96), size, 16u);  // memcpy
  GarageSticker sticker;
  sticker.area = area;
  sticker.slot = uint32_t(slot);
  sticker.id = id;
  sticker.flag = flag;
  sticker.position = *At<Vector>(position);
  sticker.angle = angle;
  sticker.size = *At<Vector>(frame.Local(96));
  GarageStageSetSticker(g, Stand(), sticker);  // GarageStage::SetSticker
}

// TuningScreen::ApplyAreaDecals: the sticker editor's stand action, then none: 1 clears
// the area's five stickers (an empty id at the origin, unit size), reloads the decals and
// refits the stand to the garage car; 2 refits it to the car rebuilt on the frame; 3 sends
// the stand command 58 and sets the area's stickers from the placed ones (the edited slot
// from the sticker being edited; areas 2 and 7, the mirrored sides, turned the other way,
// mirrored and flipped) and reloads; 4 turns the camera to the area and clears it as 1.
void ApplyAreaDecals(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 4160);
  const uint32_t position = frame.Local(112);
  auto set_vector = [](uint32_t address, float x, float y, float z, float w) {
    At<f32_be>(address)[0] = x;
    At<f32_be>(address)[1] = y;
    At<f32_be>(address)[2] = z;
    At<f32_be>(address)[3] = w;
  };
  const int32_t action = screen->stand_action;
  switch (action) {
    case 1:
    case 4: {
      if (action == 4) {
        GarageStageCommand(g, Stand(), 1u);                         // GarageStage::Command
        GarageStageCameraCommand(g, Stand(), 20u);                        // GarageStage's camera step
        GarageStageCommand(g, Stand(), screen->editor_page + 42);  // GarageStage::Command
      }
      const uint32_t size = frame.Local(action == 1 ? 144 : 128);
      set_vector(position, kZero, kZero, kZero, kOne);
      set_vector(size, kZero, kZero, kZero, kOne);
      for (int32_t slot = 0; slot < 5; slot++) {
        SetStandSticker(g, frame, position, size, screen->editor_page, slot, uint32_t(-1), 0,
                        kZero);
      }
      GarageStageReloadDecals(g, Stand());  // GarageStage::ReloadDecals
      if (action == 1) {
        FitSelectedCar(g, Stand(), 0, 0);
      }
      break;
    }
    case 2: {
      SavedCar& saved = TuningGarageCar(screen);
      Car* car = At<Car>(frame.Local(176));
      race_setup::InitCar(g, car);
      renderer::Memcpy(g, AddressOf(car), AddressOf(&saved), SavedCar::kCarBytes);  // memcpy
      car->unknown_3888 = car->unknown_3888 | 1;
      RefreshCar(g, *car);
      const int32_t id = int16_t(uint16_t(reinterpret_cast<Car*>(saved.car)->unknown_0));
      GarageStageSetCar(g, Stand(), AddressOf(car), id);  // GarageStage::SetCar
      break;
    }
    case 3: {
      GarageStageCommand(g, Stand(), 58u);  // GarageStage::Command
      const uint32_t size = frame.Local(128);
      At<f32_be>(position)[2] = kZero;
      At<f32_be>(size)[2] = kZero;
      At<f32_be>(position)[3] = kOne;
      At<f32_be>(size)[3] = kOne;
      for (int32_t slot = 0; slot < 5; slot++) {
        const TuningDecal* decal =
            slot == screen->editor_slot
                ? &screen->decal
                : guest::Element<TuningDecal>(AddressOf(screen->stickers),
                                              uint32_t(int32_t(screen->editor_page) * 5 + slot));
        At<f32_be>(size)[0] = float(decal->scale);
        At<f32_be>(size)[1] = float(decal->scale);
        const int32_t area = screen->editor_page;
        float angle = decal->angle;
        uint32_t flag = decal->flip;
        float radians = angle * kDegreesToRadians;
        At<f32_be>(position)[1] = float(int32_t(decal->y));
        At<f32_be>(position)[0] = float(int32_t(decal->x));
        if (area == 2 || area == 7) {
          angle = angle - kFullTurn;
          At<f32_be>(position)[0] = float(At<f32_be>(position)[0]) * kMinusOne;
          flag = flag == 0 ? 1 : 0;
          radians = (angle * kMinusOne) * kDegreesToRadians;
        }
        const uint32_t id = *guest::Element<u32_be>(AddressOf(screen->sticker_ids),
                                                    uint32_t(area * 5 + slot));
        SetStandSticker(g, frame, position, size, area, slot, id, flag, radians);
      }
      GarageStageReloadDecals(g, Stand());  // GarageStage::ReloadDecals
      break;
    }
  }
  screen->stand_action = -1;
}

// The stand's open flags: the bonnet's, a second one for cars 14 and 15 (probably their
// boot), and the doors' (probably).
constexpr uint32_t kStandBonnetOpen = 0x826C7F48;
constexpr uint32_t kStandBootOpen = 0x826C7F44;
constexpr uint32_t kStandDoorsOpen = 0x826C7F40;
constexpr float kByteToUnit = std::bit_cast<float>(0x3B808081u);    // 0x820021C0, 1/255
constexpr float kMetallicScale = std::bit_cast<float>(0x3B1A33CEu);  // 0x8200AC68, 0.6/255
constexpr float kMetallicValue = std::bit_cast<float>(0x3F4CCCCDu);  // 0x82001068, 0.8
constexpr float kSolidValue = std::bit_cast<float>(0x3DCCCCCDu);     // 0x82001F94, 0.1

// The stand car painted from four words (hue, saturation, value, type): pieces 0 and 1
// the color (saturation and value of 255), piece 2 the finish (type 0 solid, 1 metallic,
// others left).
void PaintStand(Guest& g, const i32_be* paint) {
  for (uint32_t piece : {0u, 1u}) {
    const float hue = float(int32_t(paint[0]));
    const float saturation = float(int32_t(paint[1])) * kByteToUnit;
    const float value = float(int32_t(paint[2])) * kByteToUnit;
    StandSetColor(g, Stand(), piece, hue, saturation, value);
  }
  if (paint[3] == 0) {
    StandSetColor(g, Stand(), 2, kZero, kZero, kSolidValue);
  } else if (paint[3] == 1) {
    const float saturation = float(int32_t(paint[1])) * kMetallicScale;
    StandSetColor(g, Stand(), 2, float(int32_t(paint[0])), saturation, kMetallicValue);
  }
}

// One of the stand's open flags brought to `open`: GarageStage::Command `open_command` or
// `close_command` when it changes.
void SetStandOpen(Guest& g, uint32_t flag, bool open, uint32_t open_command,
                  uint32_t close_command) {
  i32_be* is_open = At<i32_be>(flag);
  if (open && *is_open == 0) {
    *is_open = 1;
    GarageStageCommand(g, Stand(), open_command);  // GarageStage::Command
  } else if (!open && *is_open != 0) {
    *is_open = 0;
    GarageStageCommand(g, Stand(), close_command);  // GarageStage::Command
  }
}

// TuningScreen::UpdateStand: every update the stand's bonnet and doors opened for the
// pages that show them, the paint page's color previewed, a pending decal update applied
// once the stand is idle, then the second wheels stepped and the stand drawn.
void UpdateStand(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  const Car* car = reinterpret_cast<const Car*>(TuningGarageCar(screen).car);
  auto shows = [screen](int32_t category, uint8_t item) {
    return screen->category == category && screen->item == item;
  };
  auto state_in = [screen](std::initializer_list<int32_t> states) {
    for (int32_t state : states) {
      if (screen->state == state) {
        return true;
      }
    }
    return false;
  };
  SetStandOpen(g, kStandBonnetOpen, shows(0, 0) && state_in({5, 9, 10, 11}), 2, 3);
  if (shows(0, 1) && state_in({5, 9, 10, 11})) {
    if (car->car_id == 14 || car->car_id == 15) {
      SetStandOpen(g, kStandBootOpen, true, 2, 3);
    }
  } else if (car->car_id == 14 || car->car_id == 15) {
    SetStandOpen(g, kStandBootOpen, false, 2, 3);
  }
  SetStandOpen(g, kStandDoorsOpen, shows(5, 1) && state_in({8, 9, 10, 11}), 4, 5);

  if (shows(5, 4) && screen->state == 18) {
    PaintStand(g, &screen->picked_hue);
  }

  if (screen->stand_action != -1 && uint32_t(GarageStageIsBusy(g, Stand())) == 0) {  // IsBusy
    const int32_t action = screen->stand_action;
    if (action >= 1 && action < 5) {
      ApplyAreaDecals(g, screen);
    } else if (action >= 5 && action < 9) {
      ApplyDecals(g, screen);
    } else if (action >= 9 && action < 11) {
      ApplyDecalWord(g, screen);
    }
  }
  TuningScreenStepSecondWheels(g, screen);           // TuningScreen::StepSecondWheels
  GarageStageSetWheelWord(g, Stand(), 1u);      // GarageStage::SetWheelWord
  subtick::PerFrameLogic_GarageStageStep(g, AddressOf(Stand()), 1u, 0u);  // GarageStage::Step
}

// TuningScreen::Command16: the vinyl editor's layer page: on its first run animation 219
// played and finished when the command is to end (the command then ends), else
// restarted. Then by the row (+30732): a layer (0 to 2) has its animation restarted and
// looped and 46 restarted; the buttons (3, 4) stop the layers' animations, play the
// page's button animation and restart and loop 44 or 45. Last the help line (806).
void TuningCommand16(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      UiMoviePlayNamed(g, movie, 219, 1, 0, 0, 0);
      UiMovieFinishNamed(g, movie, 219);
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, 219, 1);
    }
    screen->unknown_9716 = 0;
  }
  // The pages' layer rows' and buttons' animations.
  static constexpr int32_t kRows[2][4] = {{195, 196, 197, 213}, {169, 170, 171, 189}};
  const uint32_t row = screen->editor_slot;
  if (row < 3) {
    const int32_t animation = kRows[screen->editor_page == 0 ? 0 : 1][row];
    Replay(g, movie, animation, 1);
    LoopNamed(movie, animation);
    UiMovieFinishNamed(g, movie, 44);
    UiMovieFinishNamed(g, movie, 45);
    Replay(g, movie, 46, 1);
  } else if (row < 5) {
    const int32_t* animations = kRows[screen->editor_page == 0 ? 0 : 1];
    for (int i = 0; i < 4; i++) {
      UiMovieFinishNamed(g, movie, animations[i]);
    }
    UiMoviePlayNamed(g, movie, animations[3], 1, 0, 0, 0);
    const int32_t button = row == 3 ? 44 : 45;
    Replay(g, movie, button, 1);
    LoopNamed(movie, button);
  }
  SetHelpLine(g, movie, 806);
}

// TuningScreen::Command13: the light kit's kind 0 page: on its first run animations 985,
// 228, 238 and 248 restarted and the bars' marker made clear; the three color bars' ends
// placed at their values (0 to 360 over 480), the row's animation (and on row 3 the
// choice's, on row 4 the color's) restarted and looped, the bar redrawn; ended when asked
// to.
void TuningCommand13(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    for (int32_t named : {985, 228, 238, 248}) {
      Replay(g, movie, named, 1);
    }
    ChildNode(FindNode(movie, 23, 1), 1)->alpha = kZero;
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  for (int32_t bar = 0; bar < 3; bar++) {
    auto bar_x = [&] {
      return float(float(int32_t(screen->light_kit_a[bar])) * kBarWidth) * kLightKitScale;
    };
    MovieNode* node = FindNode(movie, 23, 2 + bar);
    ChildNode(node, 6)->x = bar_x();
    ChildNode(node, 7)->x = bar_x();
  }
  auto loop = [&](int32_t named) {
    Replay(g, movie, named, 1);
    LoopNamed(movie, named);
  };
  switch (uint32_t(screen->light_kit_a_row)) {
    case 0:
      loop(304);
      break;
    case 1:
      loop(305);
      break;
    case 2:
      loop(306);
      break;
    case 3:
      loop(307);
      loop(screen->light_kit_a[3] + 294);
      break;
    case 4:
      loop(int32_t(screen->unknown_30528[0]) + 219);
      break;
  }
  game::SetLightKind0Bars(screen);  // TuningScreen::SetLightKind0Bar
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// UiMovie::NamedAnimationTime is -1.0: the named animation isn't playing.
bool NamedAnimationStopped(Guest& g, UiMovie* movie, int32_t named) {
  g.ctx.f1.f64 = UiMovieNamedAnimationTime(movie, named);  // UiMovie::NamedAnimationTime
  return g.ctx.f1.f64 == double(kMinusOne);
}

// TuningScreen::Command57: interior item 3's meter page: once animations 1005 and 144
// have stopped the meter row's animation (74 plus the row, 79 for row 4) restarted and
// looped; on the first run 144 and 1011 played when the command is to end (the command
// ends), else 1005; the column's pair of animations (118 and 116 for column 0, five on
// per column) set off, the second looped; outside row 4 the five slots' numbers, choice
// marks and pictures set; ended when asked to.
void TuningCommand57(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto loop = [&](int32_t named) {
    Replay(g, movie, named, 1);
    LoopNamed(movie, named);
  };
  if (NamedAnimationStopped(g, movie, 1005) && NamedAnimationStopped(g, movie, 144) &&
      screen->unknown_9720 == 0) {
    loop(screen->unknown_33564 == 4 ? 79 : screen->unknown_33564 + 74);
  }
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      Replay(g, movie, 144, 0);
      Replay(g, movie, 1011, 0);
      FinishCommand(screen->pages);
      if (screen->unknown_33564 == 4) {
        screen->unknown_9720 = 0;
      }
    } else {
      Replay(g, movie, 1005, 0);
    }
    screen->unknown_9716 = 0;
  }
  const uint32_t column = uint32_t(screen->unknown_33572);
  if (column < 5) {
    Replay(g, movie, 118 + 5 * int32_t(column), 0);
    loop(116 + 5 * int32_t(column));
  }
  if (screen->unknown_33564 != 4) {
    for (int32_t slot = 0; slot < 5; slot++) {
      MovieNode* node = FindNode(movie, 2, slot + 9);
      UiMovieSetNodeText(g, movie, ChildNode(node, 2), 380, uint32_t(slot + 1), 0u, 0u, 0u,
             0u);  // UiMovie::SetNodeText
      MovieNode* mark = ChildNode(node, 5);
      mark->visible = GetChoiceFlag(screen, uint32_t(slot)) != 0 ? 1 : 0;
      reinterpret_cast<MoviePicture*>(ChildNode(node, 6))->texture_entry =
          uint32_t(screen->unknown_33564 * 5 + slot);
    }
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// TuningScreen::PickCameraPreset: the camera (+25072) picked for the page the state,
// category and item show, the car fitted for the pages that need it, and the camera
// command given when one is picked (0 or more).
void PickCameraPreset(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);
  const Car* car = reinterpret_cast<const Car*>(TuningGarageCar(screen).car);
  const int32_t state = screen->state;
  auto pick = [screen](int32_t camera) { screen->unknown_25072 = camera; };
  // The tire camera by the tire page's row.
  auto tire_camera = [&](uint32_t row) {
    if (row < 3) {
      pick(19 + row);
    }
  };
  if (state == TuningState::kMainMenu || state == TuningState::kCategoryMenu) {
    pick(15);
    const CarSettings& settings =
        reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->settings;
    FitSelectedCar(g, Stand(), settings.levels[16], settings.levels[17]);
    GarageStageSetWord5016(g, Stand(), 0u);  // GarageStage::SetWord5016
  } else if (state == 62) {
    pick(15);
  } else {
    const int32_t category = screen->category;
    if (category == 0 && state == 5) {
      const uint8_t item = screen->item;
      if (item == 0) {
        pick(16);
      } else if (item == 1) {
        pick(car->car_id == 14 || car->car_id == 15 ? 16 : 17);
      } else if (item == 2) {
        pick(18);
      }
    }
    if (category == 1) {
      if (screen->item == 3 && (state == 5 || state == 7)) {
        pick(32);
      }
    } else if (category == 0) {
      if (state == 6) {
        pick(18);
      }
    } else if (category == 2) {
      if (state == 5) {
        pick(31);
      }
    } else if (category == 3) {
      if (state == 5 || state == 8) {
        tire_camera(screen->item);
      }
    } else if (category == 4) {
      if (state == 6 && screen->item <= 8) {
        pick(22 + screen->item);
      }
    } else if (category == 5) {
      switch (screen->item) {
        case 0:
          if (state == 16 || state == 17) {
            tire_camera(uint32_t(screen->wheel_part));
          } else if (state == 15) {
            pick(15);
          }
          break;
        case 1:
        case 2:
        case 3:
          pick(32 + screen->item);
          break;
        case 5:
          if (state >= 20 && state <= 22) {
            static constexpr int32_t kLightKitCameras[] = {37, 39, 38, 15};
            const uint32_t group = uint32_t(screen->light_kit_group);
            if (group < 4) {
              pick(kLightKitCameras[group]);
            }
          } else if (state == 19) {
            pick(15);
          }
          break;
        case 6:
          if (state == 23 && uint32_t(screen->editor_page) < 2) {
            pick(40 + screen->editor_page);
          }
          break;
        case 7:
          pick(-1);
          break;
      }
    } else if (category == 6) {
      const uint8_t item = screen->item;
      if (item == 3) {
        if (state == 54 || state == 55) {
          pick(64);
          FitSelectedCar(g, Stand(), 0, 0);
        } else if (state == 53 || (state >= 56 && state <= 58)) {
          pick(53);
          FitSelectedCar(g, Stand(), 0, 0);
        }
      } else if ((state == 6 && item == 0) || (state == 7 && item == 0)) {
        pick(50);
        FitSelectedCar(g, Stand(), 0, 0);
      } else if (state == 6 && item < 3) {
        pick(item == 1 ? 51 : 52);
        FitSelectedCar(g, Stand(), 0, 0);
        GarageStageSetWord5016(g, Stand(), 1u);  // GarageStage::SetWord5016
      }
    }
  }
  const int32_t camera = screen->unknown_25072;
  if (camera >= 0) {
    GarageStageCommand(g, Stand(), camera);  // GarageStage::Command
  }
}

// TuningScreen::Command21: the vinyl editor's layer order page: the layer moved one slot
// at a time from the order slot (+30756) to the editor's slot. Each step swaps the two
// slots' layer indices (kept in +9644 and +9648 for Command20), the layers themselves
// (sub_821FB658, sub_82205D38) and the page's two images, points the page's three layer
// textures at their images and animates the swap. Then the slot's animation restarted,
// the layers laid out and the command ended.
void TuningCommand21(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kVinylMovie);
  auto index = [screen](int32_t slot) {
    return guest::Element<u32_be>(AddressOf(screen->layer_order_indices), uint32_t(slot));
  };
  // One step; `higher` and `lower` the two slots after it.
  auto step = [&](int32_t higher, int32_t lower) {
    screen->unknown_9644 = *index(higher);
    screen->unknown_9648 = *index(lower);
    SwapLayerRecords(g, screen, higher, lower);  // The two layers' records swapped
    game::SwapOrderTextures(screen);
    const int32_t page = screen->editor_page;
    if (page == 0 || page == 1) {
      const uint32_t images = AddressOf(screen->decal_images.images);
      const int32_t first = page == 0 ? 5 : 26;
      DecalImage& a = *guest::Element<DecalImage>(images, uint32_t(first + higher + 1));
      DecalImage& b = *guest::Element<DecalImage>(images, uint32_t(first + higher));
      const uint32_t header = a.texture_header;
      const uint32_t data = a.texture_data;
      a.texture_header = b.texture_header;
      a.texture_data = b.texture_data;
      b.texture_header = header;
      b.texture_data = data;
      const uint32_t first_texture = page == 0 ? 191 : 194;
      const int32_t first_image = page == 0 ? 6 : 27;
      for (int32_t i = 0; i < 3; i++) {
        UiMovie* vinyl_movie = FindMovie(kVinylMovie);
        MovieTexture* texture = At<MovieTexture>(
            *guest::Element<u32_be>(vinyl_movie->textures.data, first_texture + i));
        texture->texture = screen->decal_images.images[first_image + i].texture_header;
      }
    }
    TuningCommand20(g, screen, screen->unknown_9644, screen->unknown_9648);
  };
  int32_t steps = int32_t(uint32_t(screen->editor_slot) - uint32_t(screen->order_slot));
  if (steps > 0) {
    do {
      steps--;
      const int32_t slot = screen->order_slot;
      const uint32_t moved = *index(slot);
      screen->order_slot = slot + 1;
      const uint32_t other = *index(slot + 1);
      *index(slot + 1) = moved;
      *index(screen->order_slot - 1) = other;
      const int32_t higher = screen->order_slot;
      step(higher, higher - 1);
    } while (steps != 0);
  } else if (steps < 0) {
    steps = -steps;
    do {
      const int32_t slot = screen->order_slot;
      const uint32_t moved = *index(slot);
      screen->order_slot = slot - 1;
      const uint32_t other = *index(slot - 1);
      *index(slot - 1) = moved;
      *index(screen->order_slot + 1) = other;
      const int32_t lower = screen->order_slot;
      step(lower + 1, lower);
    } while (--steps != 0);
  }
  if (screen->editor_page == 0) {
    Replay(g, movie, screen->editor_slot * 4 + 202, 1);
  } else if (screen->editor_page == 1) {
    Replay(g, movie, (screen->editor_slot + 44) * 4, 1);
  }
  LayOutItems(g, screen);
  FinishCommand(screen->pages);
}

constexpr float kHueToBar = std::bit_cast<float>(0x3F9CE156u);   // 0x8200B4F4, 440/359
constexpr float kByteToBar = std::bit_cast<float>(0x3FDCDCDDu);  // 0x8200B4F0, 440/255
constexpr float kDimmed = std::bit_cast<float>(0x3F19999Au);     // 0x820029EC, 0.6

// TuningScreen::Command10: the paint page (state 18): on its first run animations 979
// and 1009 restarted; the paint type's two buttons lit or dimmed by the picked type; the
// hue, saturation and value bars' two markers placed at the picked and the car's values;
// on row 0 its animation restarted and looped with the marker cleared, on row 4 (the
// type) the bars' markers cleared and the type's animation (178 or 179) restarted and
// looped; the help line (string 795), the bars redrawn; ended when asked to.
void TuningCommand10(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kTuningMovie);
  if (screen->unknown_9716 != 0) {
    Replay(g, movie, 979, 1);
    Replay(g, movie, 1009, 0);
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  }
  MovieNode* types = FindNode(movie, 21, 5);
  const bool first_type = screen->picked_paint_type == 0;
  ChildNode(types, 4)->alpha = first_type ? kOne : kDimmed;
  ChildNode(types, 5)->alpha = first_type ? kDimmed : kOne;
  auto place = [&](int32_t index, const i32_be& picked, const i32_be& car, float scale) {
    MovieNode* bar = FindNode(movie, 21, index);
    ChildNode(bar, 10)->x = float(int32_t(picked)) * scale;
    ChildNode(bar, 11)->x = float(int32_t(car)) * scale;
  };
  place(2, screen->picked_hue, screen->paint_hue, kHueToBar);
  place(3, screen->picked_saturation, screen->paint_saturation, kByteToBar);
  place(4, screen->picked_value, screen->paint_value, kByteToBar);
  auto loop = [&](int32_t named) {
    Replay(g, movie, named, 1);
    LoopNamed(movie, named);
  };
  if (screen->paint_row == 0) {
    ChildNode(FindNode(movie, 21, 1), 1)->alpha = kZero;
    loop(212);
  } else if (screen->paint_row == 4) {
    ChildNode(FindNode(movie, 21, 1), 1)->alpha = kOne;
    for (int32_t index : {2, 3, 4}) {
      ChildNode(ChildNode(FindNode(movie, 21, index), 5), 1)->alpha = kZero;
    }
    ChildNode(ChildNode(FindNode(movie, 21, 5), 3), 0)->alpha = kZero;
    loop(screen->unknown_30460[0] == 0 ? 178 : 179);
  }
  SetHelpLine(g, movie, 10, 795);
  SetPaintGradients(g, screen);  // The paint bars' colors set
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// The picked row's marks placed in scene `scene` (node 1's child 5 + row, node 0's
// children 15 + row and 26 + row, each `row` rows down) and `animation` restarted.
void PlacePickMarks(Guest& g, UiMovie* movie, int32_t scene, int32_t row, int32_t animation) {
  const float y = float(row) * kRowHeight;
  ChildNode(FindNode(movie, scene, 1), uint32_t(row + 5))->y = y;
  MovieNode* marks = FindNode(movie, scene, 0);
  ChildNode(marks, uint32_t(row + 15))->y = y;
  ChildNode(marks, uint32_t(row + 26))->y = y;
  Replay(g, movie, animation, 1);
}

// TuningScreen::MarkPick: the page's command is to end (+9720 set); the pick marked on
// the page that has marks: state 53 the accessory row priced, state 4 by category and item
// the level (power item 2, power train item 3, tires with its item's row placed too), the
// type (aero item 4, interior item 0), or for exterior item 4 animations 981 and 1010
// restarted. Then the command ends.
void MarkPick(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kTuningMovie);
  screen->unknown_9720 = 1;
  if (screen->state == TuningState::kCategoryMenu) {
    const int32_t category = screen->category;
    const uint8_t item = screen->item;
    if ((category == 0 && item == 2) || (category == 1 && item == 3)) {
      PlacePickMarks(g, movie, 28, screen->level, 486);
    } else if (category == 3) {
      FindNode(movie, 27, item + 5)->y = float(item) * kRowHeight;
      PlacePickMarks(g, movie, 30, screen->level, 629);
    } else if (category == 4 && item == 4) {
      PlacePickMarks(g, movie, 28, screen->type, 486);
    } else if (category == 5 && item == 4) {
      Replay(g, movie, 981, 1);
      Replay(g, movie, 1010, 0);
    } else if (category == 6 && item == 0) {
      PlacePickMarks(g, movie, 28, screen->type, 486);
    }
  } else if (screen->state == 53) {
    PlacePickMarks(g, movie, 28, screen->unknown_33548, 486);
  }
  FinishCommand(screen->pages);
}

// UiMovie::Finish and Play for every animation of scene `scene` (sub_8211DFF8,
// sub_8211DB38).
void ReplayScene(Guest& g, UiMovie* movie, int32_t scene) {
  UiMovieFinish(g, movie, -1, scene);
  UiMoviePlay(g, movie, -1, scene, 0u, 0u, 0u, 0u);
}

// TuningScreen::ShowOptions: the option page of the tires (scene 33), aero item 4
// (scene 31) or exterior item 1 (scene 28): on its first run the scene's animations
// restarted and the current choices' marks placed (the tires': the front's and the rear's
// options, one mark when they match); the cursor placed at the option row and its
// animations restarted (the first looped, and for the tires and exterior item 1 a second
// one played and looped); ended when asked to.
void ShowOptions(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto row_y = [](int32_t row) { return float(row) * kRowHeight; };
  auto first_run_done = [screen] {
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  };
  auto loop = [&](int32_t named, uint32_t with_next) {
    Replay(g, movie, named, with_next);
    LoopNamed(movie, named);
  };
  const int32_t category = screen->category;
  if (category == 3) {
    if (screen->unknown_9716 != 0) {
      ReplayScene(g, movie, 30);
      const TuningTireItem* tires = screen->parts.tires;
      const uint8_t item = screen->item;
      if (item == 0) {
        MovieNode* marks = FindNode(movie, 33, 0);
        ChildNode(marks, 2)->y = row_y(tires[0].unknown_64);
        if (tires[0].unknown_64 == tires[1].unknown_64 && tires[0].current == tires[1].current) {
          ChildNode(marks, 11)->visible = 0;
          ChildNode(marks, 10)->visible = 0;
          ChildNode(marks, 1)->visible = 0;
        } else {
          ChildNode(marks, 11)->visible = 1;
          MovieNode* rear = FindNode(movie, 33, 0);
          ChildNode(rear, 1)->y = row_y(tires[1].unknown_64);
          ChildNode(rear, 5)->visible = 1;
        }
      } else if (item == 1 || item == 2) {
        MovieNode* marks = FindNode(movie, 33, 0);
        ChildNode(marks, 2)->y = row_y(tires[item - 1].unknown_64);
        ChildNode(marks, item == 1 ? 11 : 10)->visible = 1;
      }
      first_run_done();
    }
    ChildNode(FindNode(movie, 33, 1), 0)->y = row_y(screen->option);
    loop(screen->option + 844, 1);
    loop(screen->option + 783, 0);
  } else if (category == 4 && screen->item == 4) {
    if (screen->unknown_9716 != 0) {
      ReplayScene(g, movie, 34);
      first_run_done();
    }
    FindNode(movie, 31, 0)->y = row_y(screen->option);
    loop(screen->option + 675, 1);
  } else if (category == 5 && screen->item == 1) {
    if (screen->unknown_9716 != 0) {
      ReplayScene(g, movie, 6);
      ChildNode(FindNode(movie, 28, 0), 2)->y = row_y(screen->parts.exterior_1.current);
      first_run_done();
    }
    ChildNode(FindNode(movie, 28, 1), 0)->y = row_y(screen->option);
    loop(screen->option + 489, 1);
    loop(screen->option + 428, 0);
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// PreviewItem's aero part (category 4): on the parts page (state 6) the type put in the
// item's stand slot (item 3's types shift down when the car has a sixth, the first going
// to 13; item 5 sets slots 8 and 9; item 8 refits the axles; item 9 is the whole set);
// on the bonnet and option pages (states 7 and 8) of item 4 the decal word asked for
// once (+9712 clear).
void PreviewAero(Guest& g, TuningScreen* screen) {
  const int32_t state = screen->state;
  if (state == 6) {
    const uint8_t item = screen->item;
    uint32_t type = screen->type;
    if (item == 9) {
      PreviewParts(g, screen, int32_t(type));
      RefitAxles(g, screen);
      return;
    }
    static constexpr int32_t kSlots[] = {0, 3, 2, 4, 5, 8, 10, 11, 12};
    if (item <= 8) {
      screen->unknown_25076 = kSlots[item];
      if (item == 3 && screen->has_sixth_type != 0 && type != 0) {
        type = type == 1 ? 13 : type - 1;
      } else if (item == 5) {
        GarageStageSetPart(g, Stand(), 8, type);  // GarageStage::SetPart
        screen->unknown_25076 = 9;
      } else if (item == 8) {
        RefitAxles(g, screen);
      }
    }
    GarageStageSetPart(g, Stand(), int32_t(screen->unknown_25076), type);  // GarageStage::SetPart
  } else if (state == 7 || state == 8) {
    if (screen->unknown_9712 == 0 && screen->item == 4) {
      // 9 and 10 the stand's decal word on and off (ApplyDecalWord).
      const uint8_t choice = state == 7 ? screen->bonnet_choice : screen->option;
      const bool on = state == 7 ? choice == 1 : choice == 0;
      if (choice == 0 || choice == 1) {
        screen->stand_action = on ? 9 : 10;
      }
    }
    screen->unknown_9712 = 0;
  }
}

// PreviewItem's interior part (category 6): item 3's accessory (states 54 and 55), items
// 0 to 2 on the parts page (state 6) and item 0's color (state 7).
void PreviewInterior(Guest& g, TuningScreen* screen) {
  const uint8_t item = screen->item;
  const int32_t state = screen->state;
  if (item == 3) {
    if (state == 54) {
      SetStandAccessory(g, uint32_t(screen->unknown_33548), 0);
    } else if (state == 55) {
      SetStandAccessory(g, uint32_t(screen->unknown_33548), uint32_t(screen->unknown_33556));
    }
  } else if (state == 6) {
    if (item == 0) {
      SetStandInteriorPair(g, screen->type, 0);
    } else if (item == 1) {
      screen->unknown_25080 = 5;
      GarageStageSetInteriorWord(g, Stand(), 5, uint32_t(screen->type));  // GarageStage::SetInteriorWord
    } else if (item == 2) {
      SetStandRecordWord(g, Stand(), screen->type);
    }
  } else if (state == 7 && item == 0) {
    SetStandInteriorPair(g, screen->type, screen->bonnet_choice);
  }
}

// TuningScreen::PreviewItem: the highlighted choice put on the stand car, by category,
// state and item (nothing in states 3 and 4). The stand's part slot used is kept in
// +25076.
void PreviewItem(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  int32_t state = screen->state;
  if (state == TuningState::kMainMenu || state == TuningState::kCategoryMenu) {
    return;
  }
  auto set_part = [&](int32_t slot, uint32_t word) {
    GarageStageSetPart(g, Stand(), slot, word);  // GarageStage::SetPart
  };
  // Power: the engine parts (state 5), the turbine (state 6).
  if (screen->category == 0 && state == 5) {
    const uint8_t item = screen->item;
    if (item == 0) {
      const uint8_t level = screen->level;
      if (IsItemAvailable(screen, level) != 0) {
        screen->unknown_25076 = 14;
        GarageStageSetInteriorClass(g, Stand(), uint32_t(level));  // GarageStage::SetInteriorClass
        set_part(screen->unknown_25076, level);
      }
    } else if (item == 1) {
      const uint8_t level = screen->level;
      if (IsItemAvailable(screen, level) != 0) {
        screen->unknown_25076 = 1;
        set_part(1, level);
      }
    } else if (item == 2) {
      screen->unknown_25076 = 17;
    }
  }
  const int32_t category = screen->category;
  if (category == 1) {
    // Power train item 3: the brake calipers.
    const uint8_t level = screen->level;
    if (screen->item != 3) {
      return;
    }
    state = screen->state;
    if (state == 5 && IsItemAvailable(screen, level) != 0) {
      SetStandCaliper(g, screen, level, 0);
    } else if (state == 7 && IsItemAvailable(screen, level) != 0) {
      SetStandCaliper(g, screen, level, screen->bonnet_choice);
    }
  } else if (category == 0) {
    if (screen->state == 6) {
      screen->unknown_25076 = 15;
      set_part(15, screen->type);
    }
  } else if (category == 2) {
    // Body: the weight level, which moves meter slots 3 and 4.
    if (screen->state != 5) {
      return;
    }
    const uint8_t level = screen->level;
    if (IsItemAvailable(screen, level) == 0) {
      return;
    }
    const MeterTables tables(frame);
    GarageStageSetInteriorLevel(g, Stand(), uint32_t(level));  // GarageStage::SetInteriorLevel
    int32_t last;
    if (level < 3) {
      GarageStageClearChoice(g, Stand(), 2u);  // GarageStage::ClearChoice
      GarageStageClearChoice(g, Stand(), 3u);  // GarageStage::ClearChoice
      tables.SetMeter(g, 0, screen->parts.meter_slots[3]);
      last = 1;
    } else {
      GarageStageClearChoice(g, Stand(), 0u);  // GarageStage::ClearChoice
      GarageStageClearChoice(g, Stand(), 1u);  // GarageStage::ClearChoice
      tables.SetMeter(g, 2, screen->parts.meter_slots[3]);
      last = 3;
    }
    tables.SetMeter(g, last, screen->parts.meter_slots[4]);
  } else if (category == 3) {
    // Tires.
    if (screen->state != 5) {
      return;
    }
    const uint8_t level = screen->level;
    if (IsItemAvailable(screen, level) != 0) {
      SetTuningTireGrade(g, uint32_t(screen->item), uint32_t(level));  // GarageStage's tire setter
    }
  } else if (category == 4) {
    PreviewAero(g, screen);
  } else if (category == 5) {
    // Exterior items 1 and 2: the aero words.
    const uint8_t item = screen->item;
    if (item == 1) {
      GarageStageSetAero2(g, Stand(), uint32_t(screen->option));  // GarageStage::SetAero2
    } else if (item == 2) {
      GarageStageSetAero(g, Stand(), uint32_t(screen->type));  // GarageStage::SetAero
    }
  } else if (category == 6) {
    PreviewInterior(g, screen);
  }
}

// TuningScreen::FillPartRows: the wheel list's rows (scene 1): each row's picture (the
// node's child 2) set to the wheel's number less one, clamped to 0 to 206, its owned
// mark (child 1) shown when the wheel is owned, and its part marks. The list shows one
// row (node 15; the stock wheels by the car's id), two (15, 16), three (14 to 16) or
// five (14 to 18) wheels around the model, wrapping at the brand's last (four, only with addon
// wheels, as five: the original drew none).
void FillPartRows(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = FindMovie(kTuningMovie);
  const SavedCar& saved = TuningGarageCar(screen);
  auto owned = [screen](int32_t model) {
    return tuning_addons::Owned(screen, uint32_t(int32_t(screen->wheel_brand)), uint32_t(model)) != 0;
  };
  auto clamp = [](MoviePicture* picture) {
    if (int32_t(picture->texture_entry) > 206) {
      picture->texture_entry = 206;
    } else if (int32_t(picture->texture_entry) < 0) {
      picture->texture_entry = 0;
    }
  };
  // Row node `index` filled for `model`, worked out again (as the original does) for each
  // use.
  auto fill = [&](int32_t index, auto model) {
    MovieNode* row = FindNode(movie, 1, index);
    MovieNode* mark = ChildNode(row, 1);
    auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(row, 2));
    picture->texture_entry = uint32_t(tuning_addons::PictureNumber(WheelNumber(screen->wheel_brand, model())) - 1);
    mark->visible = owned(model()) ? 1 : 0;
    ShowPartMarks(screen, row, screen->wheel_brand, model());
    clamp(picture);
  };
  const int32_t last = screen->wheel_last_model;
  if (last == 0) {
    HidePartMarks(g, screen);
    MovieNode* row = FindNode(movie, 1, 15);
    MovieNode* mark = ChildNode(row, 1);
    auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(row, 2));
    if (screen->wheel_brand == 0) {
      // The stock wheels: the car's own picture (an addon car's base car's).
      const uint32_t car_id = uint32_t(CarBaseId(int32_t(uint32_t(reinterpret_cast<const Car*>(saved.car)->car_id))));
      if (car_id <= 22) {
        picture->texture_entry = 184 + car_id;
      }
    } else {
      picture->texture_entry =
          uint32_t(tuning_addons::PictureNumber(WheelNumber(screen->wheel_brand, screen->wheel_model)) - 1);
    }
    mark->visible = owned(screen->wheel_model) ? 1 : 0;
    ShowPartMarks(screen, row, screen->wheel_brand, screen->wheel_model);
    clamp(picture);
  } else if (last == 1) {
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 2; r++) {
      fill(15 + r, [&] { return screen->wheel_model + r; });
    }
  } else if (last == 2) {
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 3; r++) {
      fill(14 + r, [&] {
        const int32_t model = screen->wheel_model + r - 1;
        return model >= 3 ? model - 3 : model < 0 ? model + 3 : model;
      });
    }
  } else if (last >= 3) {  // four models: only with addon wheels (no stock brand has four)
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 5; r++) {
      fill(14 + r, [&] {
        const int32_t count = screen->wheel_last_model + 1;
        const int32_t model = screen->wheel_model + r - 1;
        return model >= count ? model - count : model < 0 ? model + count : model;
      });
    }
  }
}

// TuningScreen::ShowLevels: the level page of power, power train and body (scene 28) or
// the tires (scene 30): on its first run the scene's animations restarted (scenes 5, 6
// or 7) and the current level's mark placed (the tires': the front's and the rear's);
// the cursor placed at the level and its animations restarted and looped. A list of more
// than 8 levels (power item 0, power train item 4) scrolls: its rows count from the
// window's row (+25100), and the scroll arrows' animations 976 and 1013 run.
void ShowLevels(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto row_y = [](int32_t row) { return float(row) * kRowHeight; };
  auto loop = [&](int32_t named, uint32_t with_next) {
    Replay(g, movie, named, with_next);
    LoopNamed(movie, named);
  };
  auto first_run_done = [screen] {
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  };
  const int32_t category = screen->category;
  if (category == 0 || category == 1 || category == 2) {
    // The scrolling list: power item 0 or power train item 4 with more than 8 levels.
    // (A whole list past ten rows of addon parts scrolls too: game/tuning_addons.h.)
    auto scrolls = [screen] { return tuning_addons::ScrollsLevels(screen) && screen->level_count > 8; };
    if (screen->unknown_9716 != 0) {
      ReplayScene(g, movie, category == 0 ? 5 : 6);
      MovieNode* current = ChildNode(FindNode(movie, 28, 0), 2);
      if (scrolls()) {
        const uint32_t level = screen->level;
        const uint32_t row = uint32_t(screen->unknown_25100) - level +
                             uint32_t(GetCurrentChoice(screen));
        current->y = row_y(int32_t(row));
      } else {
        current->y = row_y(GetCurrentChoice(screen));
      }
      first_run_done();
    }
    MovieNode* cursor = ChildNode(FindNode(movie, 28, 1), 0);
    cursor->y = row_y(scrolls() ? int32_t(screen->unknown_25100) : int32_t(screen->level));
    if (scrolls()) {
      loop(int32_t(screen->unknown_25100) + 428, 1);
      loop(int32_t(screen->unknown_25100) + 489, 0);
    } else {
      loop(screen->level + 428, 1);
      loop(screen->level + 489, 0);
    }
  } else if (category == 3) {
    if (screen->unknown_9716 != 0) {
      ReplayScene(g, movie, 7);
      const TuningTireItem* tires = screen->parts.tires;
      const uint8_t item = screen->item;
      if (item == 0) {
        if (tires[0].current == tires[1].current) {
          ChildNode(FindNode(movie, 30, 0), 2)->y = row_y(tires[0].current);
        } else {
          MovieNode* marks = FindNode(movie, 30, 0);
          ChildNode(marks, 2)->y = row_y(tires[0].current);
          ChildNode(marks, 11)->visible = 1;
          MovieNode* rear = FindNode(movie, 30, 0);
          ChildNode(rear, 1)->y = row_y(tires[1].current);
          ChildNode(rear, 5)->visible = 1;
        }
      } else if (item == 1 || item == 2) {
        MovieNode* marks = FindNode(movie, 30, 0);
        ChildNode(marks, 2)->y = row_y(tires[item - 1].current);
        ChildNode(marks, item == 1 ? 11 : 10)->visible = 1;
      }
      first_run_done();
    }
    ChildNode(FindNode(movie, 30, 1), 0)->y = row_y(screen->level);
    loop(screen->level + 632, 1);
  }
  if (screen->level_count > 8) {
    Replay(g, movie, 976, 1);
    loop(1013, 1);
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// The light kit pages' color bars: row node children 4 to 11 each tint their child 2.
constexpr int32_t kLightKitBarColors[8][3] = {
    {18, 173, 248}, {149, 45, 255}, {255, 137, 248}, {255, 30, 30},
    {255, 150, 30}, {255, 255, 30}, {30, 255, 30},  {255, 255, 255},
};

// The light kit pages' shared labels: the color row's (`color_row`) choice number label
// (child 12, string 452), the OK and cancel labels (row 1's children 3 and 4), node 1 of
// scene 8 hidden, the kit previewed on the stand and the color bars tinted.
void SetLightKitLabels(Guest& g, TuningScreen* screen, UiMovie* movie, int32_t scene,
                       int32_t color_row) {
  SetNodeText(g, movie, ChildNode(FindNode(movie, scene, color_row), 12), 452);
  MovieNode* buttons = FindNode(movie, scene, 1);
  SetNodeText(g, movie, ChildNode(buttons, 3), 4);
  SetNodeText(g, movie, ChildNode(buttons, 4), 5);
  SetNodeVisible(movie, 8, 1, 0);
  PreviewLightKit(g, screen);
  MovieNode* bars = FindNode(movie, scene, color_row);
  for (int32_t k = 0; k < 8; k++) {
    MovieNode* bar = ChildNode(ChildNode(bars, uint32_t(4 + k)), 2);
    bar->red = kLightKitBarColors[k][0];
    bar->green = kLightKitBarColors[k][1];
    bar->blue = kLightKitBarColors[k][2];
  }
}

// A page's help line (scene `scene`'s node 0, 10 for the menu pages): restarted, set to
// `string` (none when the row is past the page's) and scrolled.
void SetPageHelp(Guest& g, UiMovie* movie, int32_t scene, std::optional<uint32_t> string) {
  UiMovieRestartTextScroll(g, movie, scene, 0);  // UiMovie::RestartScroll
  if (string) {
    SetText(g, movie, scene, 0, *string);
  }
  UiMovieScrollText(g, movie, scene, 0, 1u);
}

// A page's on/off row help: 594 (off) or 595.
uint32_t OnOffHelp(uint32_t value) { return value == 0 ? 594 : 595; }

// TuningScreen::RefreshLightKits: the light kit pages' texts. State 19 (the group list):
// on the first run the two pictures' textures set; scene 36's rows 5 to 14 hidden, then 5
// to 8 shown with strings 273 to 275 and 272. State 20 (the kind list): scene 37's rows 5
// to 14 hidden, 5 to 7 shown with 230, 231, 245, the help by row (796, 797, 596). States
// 21 and 22 (kind 0 and kind 1's pages, scenes 23 and 24): their row labels, the shared
// labels and bars (SetLightKitLabels) and the help by row (798 to 801 or 802 to 804, the
// last row its on/off).
void RefreshLightKits(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = FindMovie(kTuningMovie);
  switch (screen->state) {
    case 19: {
      if (screen->unknown_9716 != 0) {
        SetNodeTexture(g, movie, 3, 1, 6);
        SetNodeTexture(g, movie, 3, 2, 35);
      }
      for (int32_t row = 0; row < 10; row++) {
        SetNodeVisible(movie, 36, row + 5, 0);
      }
      static constexpr uint32_t kGroupLabels[4] = {273, 274, 275, 272};
      for (int32_t row = 0; row < 4; row++) {
        SetNodeVisible(movie, 36, row + 5, 1);
        SetText(g, movie, 36, uint32_t(row + 5), kGroupLabels[row]);
      }
      break;
    }
    case 20: {
      for (int32_t row = 0; row < 10; row++) {
        SetNodeVisible(movie, 37, row + 5, 0);
      }
      static constexpr uint32_t kKindLabels[3] = {230, 231, 245};
      for (int32_t row = 0; row < 3; row++) {
        SetNodeVisible(movie, 37, row + 5, 1);
        SetText(g, movie, 37, uint32_t(row + 5), kKindLabels[row]);
      }
      static constexpr uint32_t kKindHelp[3] = {796, 797, 596};
      const uint32_t row = uint32_t(screen->light_kit_kind);
      SetPageHelp(g, movie, 10, row < 3 ? std::optional(kKindHelp[row]) : std::nullopt);
      break;
    }
    case 21: {
      SetNodeText(g, movie, ChildNode(FindNode(movie, 23, 2), 5), 232);
      SetNodeText(g, movie, ChildNode(FindNode(movie, 23, 3), 5), 233);
      SetNodeText(g, movie, ChildNode(FindNode(movie, 23, 4), 5), 234);
      SetLightKitLabels(g, screen, movie, 23, 5);
      static constexpr uint32_t kHelp[4] = {798, 799, 800, 801};
      const uint32_t row = uint32_t(screen->light_kit_a_row);
      SetPageHelp(g, movie, 10, row < 4    ? std::optional(kHelp[row])
                                    : row == 4 ? std::optional(OnOffHelp(screen->unknown_30528[0]))
                                               : std::nullopt);
      break;
    }
    case 22: {
      SetText(g, movie, 24, 13, 456);
      SetNodeText(g, movie, ChildNode(FindNode(movie, 24, 3), 5), 234);
      SetLightKitLabels(g, screen, movie, 24, 4);
      static constexpr uint32_t kHelp[3] = {802, 803, 804};
      const uint32_t row = uint32_t(screen->light_kit_b_row);
      SetPageHelp(g, movie, 10, row < 3    ? std::optional(kHelp[row])
                                    : row == 3 ? std::optional(OnOffHelp(screen->unknown_30560[0]))
                                               : std::nullopt);
      break;
    }
  }
}

// The accessory color page's swatches (scene 32 node 3's children 1 to 6, each tinting
// its child 2): one set for accessory row 1, another for the rest.
constexpr int32_t kAccessorySwatches[2][6][3] = {
    {{255, 255, 255}, {240, 30, 30}, {30, 30, 240}, {240, 240, 30}, {50, 200, 0}, {255, 140, 200}},
    {{255, 255, 255}, {255, 30, 30}, {30, 255, 255}, {30, 220, 30}, {240, 220, 30},
     {255, 140, 200}},
};

// TuningScreen::RefreshInterior: the interior pages' texts. State 53 (the interior list):
// the two pictures' textures (the first by the first run and interior item 3's mode) and
// help 649. State 54 (the accessory list): scene 28's rows (child 5, string 376, then
// three numbered rows of 380), its four slots shown with each owned mark (texture entry
// 0 owned, 1 not), the help by the accessory row (596, 851 to 853). State 55 (the
// accessory color): the swatches shown and tinted. State 56 (the meter list): the remove
// row hidden or shown by the meter row, the color mark's picture (texture entry 10 for
// meter columns 0 to 2, else 27), the help by the row (856, 854, 855, 857, 596). States 57
// and 58 (the meter slots): scene 2's slot rows hidden but the meter slot's, the help by
// whether the slot can be used, the row and the slot's meter (on 57 the choices
// previewed).
void RefreshInterior(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = FindMovie(kTuningMovie);
  switch (screen->state) {
    case 53: {
      const uint32_t first =
          screen->unknown_9716 != 0 ? 7 : screen->interior_3_mode != 0 ? 43 : 42;
      SetNodeTexture(g, movie, 3, 1, first);
      SetNodeTexture(g, movie, 3, 2, 41);
      SetPageHelp(g, movie, 10, 649);
      break;
    }
    case 54: {
      if (screen->unknown_9716 != 0) {
        SetNodeTexture(g, movie, 3, 1, 41);
        SetNodeTexture(g, movie, 3, 2, 42);
      }
      SetNodeTexture(g, movie, 3, 2, 42);
      for (uint32_t row = 0; row < 10; row++) {
        ChildNode(FindNode(movie, 28, 1), row + 5)->visible = 0;
      }
      MovieNode* label = ChildNode(FindNode(movie, 28, 1), 5);
      label->visible = 1;
      SetNodeText(g, movie, label, 376);
      for (uint32_t row = 1; row < 4; row++) {
        label = ChildNode(FindNode(movie, 28, 1), row + 5);
        label->visible = 1;
        UiMovieSetNodeText(g, movie, label, 380, row, 0u, 0u, 0u, 0u);
      }
      for (uint32_t k = 26; k < 36; k++) {
        MovieNode* slots = FindNode(movie, 28, 0);
        ChildNode(slots, k - 11)->visible = 0;
        ChildNode(slots, k)->visible = 0;
      }
      for (uint32_t slot = 0; slot < 4; slot++) {
        MovieNode* slots = FindNode(movie, 28, 0);
        ChildNode(slots, slot + 15)->visible = 1;
        auto* mark = reinterpret_cast<MoviePicture*>(ChildNode(slots, 38 + 2 * slot));
        mark->texture_entry = GetChoiceFlag(screen, slot) != 0 ? 0 : 1;
        ChildNode(slots, slot + 26)->visible = 1;
      }
      static constexpr uint32_t kHelp[4] = {596, 851, 852, 853};
      const uint32_t row = uint32_t(screen->unknown_33548);
      SetPageHelp(g, movie, 10, row < 4 ? std::optional(kHelp[row]) : std::nullopt);
      break;
    }
    case 55: {
      for (uint32_t child = 1; child < 7; child++) {
        ChildNode(FindNode(movie, 32, 3), child)->visible = 0;
      }
      MovieNode* swatches = FindNode(movie, 32, 3);
      const auto& colors = kAccessorySwatches[screen->unknown_33548 == 1 ? 1 : 0];
      for (uint32_t child = 1; child < 7; child++) {
        MovieNode* swatch = ChildNode(swatches, child);
        MovieNode* tint = ChildNode(swatch, 2);
        swatch->visible = 1;
        tint->red = colors[child - 1][0];
        tint->green = colors[child - 1][1];
        tint->blue = colors[child - 1][2];
      }
      break;
    }
    case 56: {
      const bool remove_row = screen->unknown_33564 == 4;
      SetNodeVisible(movie, 2, 2, remove_row ? 0 : 1);
      if (screen->unknown_9716 != 0) {
        SetNodeTexture(g, movie, 3, 1, 41);
        SetNodeTexture(g, movie, 3, 2, 43);
      }
      SetNodeTexture(g, movie, 3, 2, 43);
      SetNodeVisible(movie, -1, 17, screen->unknown_33564 == 4 ? 0 : 1);
      const int32_t column = screen->unknown_33572;
      reinterpret_cast<MoviePicture*>(ChildNode(FindNode(movie, -1, 17), 0))->texture_entry =
          column >= 0 && column <= 2 ? 10 : 27;
      static constexpr uint32_t kHelp[5] = {856, 854, 855, 857, 596};
      const uint32_t row = uint32_t(screen->unknown_33564);
      SetPageHelp(g, movie, 10, row < 5 ? std::optional(kHelp[row]) : std::nullopt);
      break;
    }
    case 57:
    case 58: {
      SetNodeVisible(movie, -1, 19, 0);
      if (screen->unknown_33564 == 4) {
        SetNodeVisible(movie, 2, 2, 0);
      }
      for (int32_t row = 0; row < 5; row++) {
        SetNodeVisible(movie, 2, row + 4, 0);
      }
      const int32_t slot = int32_t(screen->unknown_33576[0]);
      SetNodeVisible(movie, 2, slot + 4, 1);
      // TuningScreen::IsSlotAvailable
      const bool available = int32_t(TuningSlotAvailable(screen, slot)) != 0;
      const int32_t row = screen->unknown_33564;
      if (!available) {
        SetPageHelp(g, movie, 10, row == 4 ? 865 : 860);
      } else if (row == 4 &&
                 *guest::Element<i32_be>(AddressOf(screen->parts.meter_slots), uint32_t(slot)) ==
                     -1) {
        SetPageHelp(g, movie, 10, 864);
      } else if (uint32_t(row) < 4) {
        SetText(g, movie, 10, 0, uint32_t(854 + row));  // Not rescrolled.
      } else if (row == 4) {
        SetPageHelp(g, movie, 10, 596);
      }
      if (screen->state == 57) {
        PreviewInteriorChoices(g, screen);
      }
      break;
    }
  }
}

// The vinyl editor's layer images on the color page's pictures: page 0's movie 13
// textures 181, 183 and 184 from images 0 to 2, page 1's 175, 177 and 178 from 21 to 23.
void SetVinylColorTextures(UiMovie* movie, TuningScreen* screen, int32_t page) {
  static constexpr uint32_t kTextures[2][3] = {{181, 183, 184}, {175, 177, 178}};
  static constexpr int kFirstImage[2] = {0, 21};
  for (int i = 0; i < 3; i++) {
    const uint32_t texture = *guest::Element<u32_be>(movie->textures.data, kTextures[page][i]);
    reinterpret_cast<MovieTexture*>(guest::Host(texture))->texture =  // 0 included
        screen->decal_images.images[kFirstImage[page] + i].texture_header;
  }
}

// TuningScreen::RefreshMovie13: the vinyl editor (movie 13). Always: the header (the
// player's name, money, day, weekday), the button bar (nodes 0 and 1 shown, 2 clear, 10
// hidden, 4 to 7's textures), the layer rows hidden and shown, the operation labels
// (strings 458 to 460, 463, 464), the edited decal's x, y, angle (as a whole number),
// scale (string 453) and flip (string 1 when not flipped, else 0), the layers laid out
// (but on state 28) and the layer marks hidden. Then by state: 34 the free look (rows
// hidden, node 1 hidden, 10 shown, the bar's textures, node 3 at x 144); 28 the image
// picker's labels (page 0 scene 26, page 1 scene 25, the other hidden); 27 the layer
// marks shown; 26 the edit page's labels and help (813 to 816, 818 to 820 by its row);
// 25 the operation page's labels and help (807 to 810); 24 the color page (page 0 scene
// 28, page 1 scene 27, the layer images on its pictures); 23 the layer list's labels.
void RefreshVinylEditor(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  UiMovieSetChildNameText(g, movie, 0, 6, AddressOf(screen->save_copy));
  UiMovieSetNumberText(g, movie, 0, 9, uint32_t(int32_t(screen->money)));
  SetText(g, movie, 0, 13, kNumberString, uint32_t(int32_t(screen->day)));
  SetNodeTexture(g, movie, 0, 11, uint32_t(int32_t(screen->weekday)));
  SetNodeVisible(movie, 1, 0, 1);
  SetNodeVisible(movie, 1, 1, 1);
  FindNode(movie, 1, 2)->alpha = kZero;
  SetNodeVisible(movie, 1, 10, 0);
  SetNodeTexture(g, movie, 1, 4, 0);
  SetNodeTexture(g, movie, 1, 5, 0);
  SetNodeTexture(g, movie, 1, 6, 1);
  SetNodeTexture(g, movie, 1, 7, 1);
  ShowItems(g, screen, false);
  ShowItems(g, screen, true);
  SetText(g, movie, -1, 39, 463);
  SetText(g, movie, -1, 41, 464);
  SetText(g, movie, -1, 43, 458);
  SetText(g, movie, -1, 44, 459);
  SetText(g, movie, -1, 45, 460);
  const TuningDecal& decal = screen->decal;
  SetText(g, movie, -1, 34, kNumberString, uint32_t(int32_t(decal.x)));
  SetText(g, movie, -1, 35, kNumberString, uint32_t(int32_t(decal.y)));
  SetText(g, movie, -1, 36, kNumberString, uint32_t(TruncateToInt32(float(decal.angle))));
  SetText(g, movie, -1, 37, 453, std::bit_cast<uint64_t>(double(float(decal.scale))));
  SetText(g, movie, -1, 38, decal.flip == 0 ? 1 : 0);
  if (screen->state != 28) {
    LayOutItems(g, screen);
  }
  ShowOptionMarks(g, screen, false);
  switch (screen->state) {
    case 34:
      ShowItems(g, screen, false);
      SetNodeVisible(movie, 1, 0, 1);
      SetNodeVisible(movie, 1, 1, 0);
      SetNodeVisible(movie, 1, 10, 1);
      SetNodeTexture(g, movie, 1, 4, 0);
      SetNodeTexture(g, movie, 1, 5, 1);
      FindNode(movie, 1, 3)->x = kFreeLookX;
      break;
    case 28: {
      const int32_t page = screen->editor_page;
      const uint32_t image = screen->picked_image;
      if (page == 0) {
        SetText(g, movie, 26, 2, image + 1443);
        SetText(g, movie, 26, 10, 1242);
        SetText(g, movie, 26, 7, 450);
        SetText(g, movie, 26, 8, kNumberString, uint32_t(screen->picked_image + 1));
        SetText(g, movie, 26, 9, kNumberString, 5);
      } else if (page == 1) {
        SetText(g, movie, 25, 2, image + 1249);
        SetText(g, movie, 25, 10, screen->image_group + 1230);
        SetText(g, movie, 25, 7, 450);
        SetText(g, movie, 25, 8, kNumberString, uint32_t(screen->picked_image + 1));
        SetText(g, movie, 25, 9, kNumberString, 194);
      }
      SetNodeVisible(movie, -1, 26, 0);
      SetNodeVisible(movie, -1, 25, 0);
      if (screen->editor_page == 0) {
        SetNodeVisible(movie, -1, 26, 1);
      } else if (screen->editor_page == 1) {
        SetNodeVisible(movie, -1, 25, 1);
      }
      break;
    }
    case 27:
      ShowOptionMarks(g, screen, true);
      ShowItems(g, screen, false);
      break;
    case 26: {
      static constexpr uint32_t kLabels[5] = {457, 458, 459, 460, 462};
      MovieNode* rows = FindNode(movie, 11, 1);
      for (uint32_t k = 0; k < 5; k++) {
        SetNodeText(g, movie, ChildNode(rows, 5 + k), kLabels[k]);
      }
      MovieNode* buttons = FindNode(movie, 11, 0);
      SetNodeText(g, movie, ChildNode(buttons, 4), 4);
      SetNodeText(g, movie, ChildNode(buttons, 5), 5);
      const int32_t row = screen->edit_row;
      ChildNode(FindNode(movie, 11, 1), 0)->visible = row >= 0 && row <= 4 ? 1 : 0;
      static constexpr uint32_t kHelp[7] = {813, 814, 815, 816, 818, 819, 820};
      const uint32_t help_row = uint32_t(screen->edit_row);
      SetPageHelp(g, movie, 2, help_row < 7 ? std::optional(kHelp[help_row]) : std::nullopt);
      SetNodeVisible(movie, 1, 1, 0);
      break;
    }
    case 25: {
      SetText(g, movie, 10, 5, 333);
      SetText(g, movie, 10, 6, 334);
      SetText(g, movie, 10, 7, 335);
      SetText(g, movie, 10, 8, 336);
      static constexpr uint32_t kHelp[4] = {807, 808, 809, 810};
      const uint32_t operation = uint32_t(screen->editor_operation);
      SetPageHelp(g, movie, 2, operation < 4 ? std::optional(kHelp[operation]) : std::nullopt);
      break;
    }
    case 24: {
      SetNodeVisible(movie, -1, 28, 0);
      SetNodeVisible(movie, -1, 27, 0);
      const int32_t page = screen->editor_page;
      if (page == 0) {
        SetNodeVisible(movie, -1, 28, 1);
        SetVinylColorTextures(movie, screen, 0);
      } else if (page == 1) {
        SetNodeVisible(movie, -1, 27, 1);
        SetVinylColorTextures(movie, screen, 1);
      }
      SetText(g, movie, 9, 4, 4);
      SetText(g, movie, 9, 5, 5);
      SetNodeVisible(movie, 1, 1, 0);
      break;
    }
    case 23:
      for (int32_t row = 5; row < 15; row++) {
        SetNodeVisible(movie, 3, row, 0);
      }
      SetNodeVisible(movie, 3, 5, 1);
      SetText(g, movie, 3, 5, 276);
      SetNodeVisible(movie, 3, 6, 1);
      SetText(g, movie, 3, 6, 274);
      ShowItems(g, screen, false);
      break;
  }
}

// Aero item 3's type help: 630 when type `type`'s body kit can be fitted with the garage
// car's current kit (table 77's flags for the type, table 82's for aero item 9's current
// kit), else 631; type -1 (none) without a kit: 866. The parts lists and records are built
// on the caller's frame.
uint32_t BodyKitTypeHelp(Guest& g, TuningScreen* screen, const guest::StackFrame& frame,
                         int32_t type) {
  const uint32_t parts = frame.Local(176), copy = frame.Local(96);
  const uint32_t type_part = frame.Local(144), kit_part = frame.Local(224);
  const uint32_t car_id = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id;
  const uint32_t found = guest::AddressOf(GetCarPartsInto(At<u32_be>(parts), car_id));  // Params::GetCarParts
  renderer::Memcpy(g, copy, found, 36u);                      // memcpy
  auto flags = [](uint32_t record) {  // A record's flags, address 0 included.
    return uint32_t(reinterpret_cast<const AeroPart*>(guest::Host(record))->unknown_24);
  };
  const uint32_t type_flags =
      flags(guest::AddressOf(GetAeroPartOf(g, 77, At<AeroPart36>(type_part), At<u32_be>(copy), type)));  // AeroParts::Get77
  const uint32_t kit_flags = flags(guest::AddressOf(GetAeroPartOf(g, 82, At<AeroPart36>(kit_part), At<u32_be>(copy),
                                          screen->parts.aero_9_current)));  // AeroParts::Get82
  if (screen->parts.aero_9_current == 0 && type == -1) {
    return 866;
  }
  bool fits;
  if (screen->parts.aero_9_current == 0 || (kit_flags & 2) != 0) {
    fits = (type_flags & 1) != 0;
  } else {
    fits = (kit_flags & 4) != 0;
  }
  return fits ? 630 : 631;
}

// A scrolled aero type list (addon parts) hid the current type's mark (its
// row out of the window): shown again on the next aero type page.
static bool g_type_mark_hidden = false;

// TuningScreen::ShowTypes: the type page (scene 28's list, or scene 29's for power item
// 2): on its first run the scene's animations restarted and the current type's mark
// placed; the cursor placed at the type and its animations restarted and looped. Aero
// (scene 6, or 8 for item 4) also runs the scroll arrows past 8 types and sets the help
// by item (627 to 637, item 3's by its body kit); exterior item 2 and interior item 2
// use scene 8, exterior item 3 and interior items 0 and 1 scene 6 (interior item 0 with
// animations 1011 and 0). Then the command is ended when asked to.
void ShowTypes(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 320);
  UiMovie* movie = FindMovie(kTuningMovie);
  auto row_y = [](int32_t row) { return float(row) * kRowHeight; };
  auto loop = [&](int32_t named, uint32_t with_next) {
    Replay(g, movie, named, with_next);
    LoopNamed(movie, named);
  };
  auto first_run_done = [screen] {
    if (screen->unknown_9720 != 0) {
      screen->unknown_9720 = 0;
    }
    screen->unknown_9716 = 0;
  };
  auto play_scene = [&](int32_t scene, uint32_t with_next) {
    UiMovieFinish(g, movie, -1, scene);
    UiMoviePlay(g, movie, -1, scene, with_next, 0u, 0u, 0u);
  };
  auto mark_current = [&](int32_t current) {
    ChildNode(FindNode(movie, 28, 0), 2)->y = row_y(current);
  };
  auto place_cursor = [&] { ChildNode(FindNode(movie, 28, 1), 0)->y = row_y(screen->type); };
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  if (category == 0 && item == 2) {
    if (screen->unknown_9716 != 0) {
      Replay(g, movie, 989, 0);
      first_run_done();
    }
    FindNode(movie, 29, 0)->y = row_y(screen->type);
    loop(screen->type + 532, 1);
  } else if (category == 4 && tuning_addons::ScrollsTypes(screen)) {
    // Types past ten rows (addon parts): the window's rows (type_list_row the cursor's).
    const int32_t window_row = int32_t(uint32_t(screen->type_list_row));
    const int32_t first = int32_t(screen->type) - window_row;
    if (screen->unknown_9716 != 0) {
      play_scene(6, 1);
      Replay(g, movie, 1011, 0);
      first_run_done();
    }
    MovieNode* current = ChildNode(FindNode(movie, 28, 0), 2);
    const int32_t current_row = GetCurrentChoice(screen) - first;
    current->y = row_y(current_row);
    current->visible = current_row >= 0 && current_row <= 7 ? 1 : 0;
    g_type_mark_hidden = current->visible == 0;
    ChildNode(FindNode(movie, 28, 1), 0)->y = row_y(window_row);
    loop(window_row + 428, 1);
    loop(window_row + 489, 0);
    Replay(g, movie, 976, 1);
    loop(1013, 1);
    static constexpr uint32_t kHelp[10] = {627, 628, 629, 0, 632, 633, 634, 635, 636, 637};
    UiMovieRestartTextScroll(g, movie, 10, 0);  // UiMovie::RestartScroll
    if (screen->item <= 9) {
      SetText(g, movie, 10, 0,
              screen->item == 3 ? BodyKitTypeHelp(g, screen, frame, screen->type) : kHelp[screen->item]);
    }
    UiMovieScrollText(g, movie, 10, 0, 1u);
  } else if (category == 4) {
    if (g_type_mark_hidden) {
      ChildNode(FindNode(movie, 28, 0), 2)->visible = 1;  // shown again after a scrolled list hid it
      g_type_mark_hidden = false;
    }
    if (screen->unknown_9716 != 0) {
      play_scene(screen->item == 4 ? 8 : 6, 1);
      Replay(g, movie, 1011, 0);
      MovieNode* current = ChildNode(FindNode(movie, 28, 0), 2);
      current->y = row_y(screen->item == 4 ? int32_t(screen->parts.unknown_36368)
                                           : GetCurrentChoice(screen));
      first_run_done();
    }
    place_cursor();
    loop(screen->type + 428, 1);
    loop(screen->type + 489, 0);
    if (screen->type_count > 8) {
      Replay(g, movie, 976, 1);
      loop(1013, 1);
    }
    // Item 3 (0 here) is BodyKitTypeHelp's.
    static constexpr uint32_t kHelp[10] = {627, 628, 629, 0, 632, 633, 634, 635, 636, 637};
    const uint8_t help_item = screen->item;
    UiMovieRestartTextScroll(g, movie, 10, 0);  // UiMovie::RestartScroll
    if (help_item <= 9) {
      const uint32_t help = help_item == 3 ? BodyKitTypeHelp(g, screen, frame, screen->type)
                                        : kHelp[help_item];
      SetText(g, movie, 10, 0, help);
    }
    UiMovieScrollText(g, movie, 10, 0, 1u);
  } else if ((category == 5 || category == 6) && item == 2) {
    if (screen->unknown_9716 != 0) {
      play_scene(8, 0);
      mark_current(GetCurrentChoice(screen));
      first_run_done();
    }
    place_cursor();
    loop(screen->type + 489, 1);
  } else if ((category == 5 && item == 3) || (category == 6 && (item == 0 || item == 1))) {
    if (screen->unknown_9716 != 0) {
      if (category == 6 && item == 0) {
        play_scene(6, 1);
        Replay(g, movie, 1011, 0);
        Replay(g, movie, 0, 0);
      } else {
        play_scene(6, 0);
      }
      mark_current(GetCurrentChoice(screen));
      first_run_done();
    }
    place_cursor();
    loop(screen->type + 428, 1);
    loop(screen->type + 489, 0);
  }
  if (screen->unknown_9724 != 0) {
    FinishCommand(screen->pages);
    screen->unknown_9724 = 0;
  }
}

// GarageStage::SetLightKit for light slot `group`: its kind, value and color (scaled from
// 0 to 360 to 0 to 1).
void SetStandLightKit(Guest& g, int32_t group, int32_t kind, int32_t value, float red,
                      float green, float blue) {
  g.ctx.f1.f64 = red;
  g.ctx.f2.f64 = green;
  g.ctx.f3.f64 = blue;
  GarageStageSetLightKit(g, Stand(), group, kind, value, float(g.ctx.f1.f64), float(g.ctx.f2.f64), float(g.ctx.f3.f64));  // GarageStage::SetLightKit
}

// The garage car's light slot `group` back on the stand: its kind 0 kit (the group's
// colors), its kind 1 kit (fixed 0.5 red and green), or cleared; `kind_1_first` checks
// kind 1 before kind 0 (the kind 1 page).
void RestoreLightKit(Guest& g, TuningScreen* screen, int32_t group, bool kind_1_first) {
  const i32_be* slots = screen->unknown_30628;
  auto has_kind_0 = [&] { return screen->unknown_30580[group] != 0; };
  auto has_kind_1 = [&] { return slots[8 + group] != 0; };
  auto kind_0 = [&] {
    SetStandLightKit(g, group, 1, slots[4 + group],
                     float(int32_t(screen->light_kit_colors_a[group])) * kLightKitScale,
                     float(int32_t(screen->light_kit_colors_b[group])) * kLightKitScale,
                     float(int32_t(slots[group])) * kLightKitScale);
  };
  auto kind_1 = [&] {
    SetStandLightKit(g, group, int32_t(uint32_t(slots[12 + group]) + 2), slots[20 + group], kHalf,
                     kHalf,
                     float(int32_t(slots[16 + group])) * kLightKitScale);
  };
  if (kind_1_first ? has_kind_1() : has_kind_0()) {
    kind_1_first ? kind_1() : kind_0();
  } else if (kind_1_first ? has_kind_0() : has_kind_1()) {
    kind_1_first ? kind_0() : kind_1();
  } else {
    GarageStageClearLightKit(g, Stand(), group);  // GarageStage::ClearLightKit
  }
}

// TuningScreen::RestoreStand: the garage car's current choice of the menu's item put back
// on the stand car (after a preview), by category and item: the stand's part slots and
// setters, the tires by axle, the meters by slot, the wheels (both or each axle), the
// paint and the light kits.
void RestoreStand(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 224);
  TuningPartTables& t = screen->parts;
  auto set_part = [&](int32_t slot, uint32_t word) {
    GarageStageSetPart(g, Stand(), slot, word);  // GarageStage::SetPart
  };
  auto by_class = [&](i32_be* table) {
    return uint32_t(*guest::Element<i32_be>(AddressOf(table), uint32_t(t.price_class)));
  };
  const uint8_t item = screen->item;
  switch (screen->category) {
    case 0:
      if (item == 0) {
        GarageStageSetInteriorClass(g, Stand(), by_class(t.power_current));  // GarageStage::SetInteriorClass
        set_part(14, by_class(t.power_current));
      } else if (item == 1) {
        set_part(1, by_class(t.power_1_current));
      } else if (item == 2) {
        set_part(15, uint32_t(t.unknown_35024));
      }
      break;
    case 1:
      if (item == 3) {
        SetStandCaliper(g, screen, uint32_t(t.train_3_current), uint32_t(t.unknown_35496));
      }
      break;
    case 2: {
      // The weight level, which moves meter slots 3 and 4.
      GarageStageSetInteriorLevel(g, Stand(), uint32_t(t.body.current));  // GarageStage::SetInteriorLevel
      const MeterTables tables(frame, 112);
      int32_t last;
      if (t.body.current < 3) {
        GarageStageClearChoice(g, Stand(), 2u);  // GarageStage::ClearChoice
        GarageStageClearChoice(g, Stand(), 3u);  // GarageStage::ClearChoice
        tables.SetMeter(g, 0, t.meter_slots[3]);
        last = 1;
      } else {
        GarageStageClearChoice(g, Stand(), 0u);  // GarageStage::ClearChoice
        GarageStageClearChoice(g, Stand(), 1u);  // GarageStage::ClearChoice
        tables.SetMeter(g, 2, t.meter_slots[3]);
        last = 3;
      }
      tables.SetMeter(g, last, t.meter_slots[4]);
      break;
    }
    case 3: {
      // The tires' words by level ({0, 1, 1, 2, 2} on the frame at +128, read unchecked).
      const uint32_t words = frame.Local(128);
      int32_t i = 0;
      for (int32_t word : {0, 1, 1, 2, 2}) {
        *guest::Element<i32_be>(words, uint32_t(i++)) = word;
      }
      auto set_tires = [&](uint32_t axle, int32_t level) {
        GarageStageSetTireGrade(g, Stand(), axle,
               uint32_t(*guest::Element<i32_be>(words, uint32_t(level))));  // GarageStage::SetTires
      };
      if (item == 0) {
        set_tires(1, t.tires[0].current);
        set_tires(2, t.tires[1].current);
      } else if (item == 1) {
        set_tires(1, t.tires[0].current);
      } else if (item == 2) {
        set_tires(2, t.tires[1].current);
      }
      break;
    }
    case 4:
      switch (item) {
        case 0:
          set_part(0, uint32_t(t.aero[0].current));
          break;
        case 1:
          set_part(3, uint32_t(t.aero[1].current));
          break;
        case 2:
          set_part(2, uint32_t(t.aero[2].current));
          break;
        case 3: {
          // With a sixth type the types shift down, the first going to 13.
          int32_t type = t.aero_3.current;
          if (screen->has_sixth_type != 0 && type != 0) {
            type = type == 1 ? 13 : type - 1;
          }
          set_part(4, uint32_t(type));
          break;
        }
        case 4:
          set_part(5, uint32_t(t.unknown_36368));
          // 9 and 10 the stand's decal word on and off (ApplyDecalWord).
          if (t.aero_4_current == 0) {
            screen->stand_action = 10;
          } else if (t.aero_4_current == 1) {
            if (t.unknown_36376 == 0) {
              screen->stand_action = 9;
            } else if (t.unknown_36376 == 1) {
              screen->stand_action = 10;
            }
          }
          break;
        case 5:
          set_part(8, uint32_t(t.aero_5_to_8[0].current));
          break;
        case 6:
          set_part(10, uint32_t(t.aero_5_to_8[1].current));
          break;
        case 7:
          set_part(11, uint32_t(t.aero_5_to_8[2].current));
          break;
        case 8:
          set_part(12, uint32_t(t.aero_5_to_8[3].current));
          RefitAxles(g, screen);
          break;
        case 9:
          PreviewParts(g, screen, t.aero_9_current);
          RefitAxles(g, screen);
          break;
      }
      break;
    case 5:
      if (item == 0) {
        auto preview_wheel = [&](int32_t number, uint32_t which) {
          TuningScreenPreviewWheel(g, screen, number, which);  // TuningScreen::PreviewWheel
        };
        switch (uint32_t(screen->wheel_part)) {
          case 0:
            if (screen->unknown_25232[2] != 0) {
              preview_wheel(screen->wheel_current[1], 1);
              preview_wheel(screen->wheel_current[2], 2);
              screen->unknown_25232[2] = 0;
            } else {
              preview_wheel(screen->wheel_current[0], 0);
            }
            break;
          case 1:
            preview_wheel(screen->wheel_current[1], 1);
            break;
          case 2:
            preview_wheel(screen->wheel_current[2], 2);
            break;
        }
        screen->second_wheels_step = 1;
      } else if (item == 1) {
        GarageStageSetAero2(g, Stand(), uint32_t(t.exterior_1.current));  // GarageStage::SetAero2
      } else if (item == 2) {
        GarageStageSetAero(g, Stand(), uint32_t(t.exterior_2.current));  // GarageStage::SetAero
      } else if (item == 4) {
        PaintStand(g, &screen->paint_hue);
      } else if (item == 5) {
        if (screen->light_kit_kind == 0 || screen->light_kit_kind == 1) {
          const bool kind_1_first = screen->light_kit_kind == 1;
          for (int32_t group = 0; group < 3; group++) {
            RestoreLightKit(g, screen, group, kind_1_first);
          }
        } else {
          // GarageStage::ClearLightKit
          GarageStageClearLightKit(g, Stand(), int32_t(screen->light_kit_group));
        }
      }
      break;
    case 6:
      if (item == 0) {
        SetStandInteriorPair(g, uint32_t(t.interior_0_current), uint32_t(t.unknown_36712));
      } else if (item == 1) {
        // GarageStage::SetInteriorWord
        GarageStageSetInteriorWord(g, Stand(), 5, uint32_t(t.interior_1.current));
      } else if (item == 2) {
        SetStandRecordWord(g, Stand(), uint32_t(t.interior_2.current));
      } else if (item == 3) {
        if (screen->interior_3_mode == 0) {
          SetStandAccessory(g, uint32_t(t.accessory_current), uint32_t(t.unknown_33620));
        } else if (screen->interior_3_mode == 1) {
          const MeterTables tables(frame, 112);
          const uint32_t slot = uint32_t(screen->unknown_33576[0]);
          int32_t position = MeterPosition(screen, slot);
          if (position == -1) {
            position = 0;
          }
          tables.SetMeter(g, position,
                          *guest::Element<i32_be>(AddressOf(t.meter_slots), slot));
        }
      }
      break;
  }
}

// The aero part pictures: for each car with them, four rows of ten words (by aero item),
// built on the frame at the original's offsets, and the rows' pointer table (four row
// addresses, then six 0 words).
struct AeroPictureTable {
  uint16_t at;          // The pointer table's frame offset.
  uint16_t rows_at[4];  // Each row's frame offset.
  int8_t rows[4][10];
};

// Generated from the original's stores (test/tools/frametrace.py).
constexpr AeroPictureTable kAeroPictureTables[18] = {
    {3472, {2944, 112, 2224, 208},
     {{6, 6, 6, 23, -1, -1, -1, -1, -1, -1},
      {32, 32, 32, -1, 32, -1, -1, -1, -1, -1},
      {3, 3, 3, 32, 23, -1, -1, -1, -1, -1},
      {23, 23, 23, 23, 6, -1, -1, -1, -1, -1}}},
    {3520, {3280, 1456, 2896, 1552},
     {{28, 28, 28, 28, 6, -1, -1, -1, -1, -1},
      {9, 9, 3, -1, -1, -1, -1, -1, -1, -1},
      {3, 3, 6, -1, -1, -1, -1, -1, -1, -1},
      {6, 6, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {3568, {3040, 304, 2320, 400},
     {{32, 32, 32, 11, -1, -1, -1, -1, -1, -1},
      {11, 11, 11, 32, -1, 32, -1, -1, -1, -1},
      {28, 28, 28, -1, 28, -1, -1, -1, -1, -1},
      {25, 25, 25, 28, -1, -1, -1, -1, -1, -1}}},
    {3616, {3088, 1264, 2800, 1360},
     {{-1, -1, -1, 28, -1, -1, -1, -1, -1, -1},
      {27, 27, 27, 27, 28, -1, -1, -1, -1, -1},
      {28, 28, -1, 28, -1, -1, -1, -1, -1, -1},
      {28, 28, 28, -1, -1, -1, -1, -1, -1, -1}}},
    {3664, {3328, 880, 2608, 976},
     {{28, 28, 28, 28, -1, -1, -1, -1, -1, 25},
      {6, 6, 6, 6, -1, -1, -1, -1, 3, -1},
      {28, 28, 28, 28, -1, -1, -1, -1, -1, -1},
      {3, 3, 3, -1, 6, -1, -1, -1, -1, -1}}},
    {3712, {352, 448, 544, 640},
     {{11, 11, 11, -1, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {3760, {2752, 2032, 2848, 2128},
     {{12, 6, 12, -1, 11, -1, -1, -1, -1, 5},
      {11, 11, 11, -1, 11, -1, -1, -1, -1, -1},
      {11, 11, 11, 11, -1, -1, -1, -1, -1, -1},
      {11, 11, 11, -1, -1, -1, -1, -1, -1, -1}}},
    {3808, {16, 64, 160, 256},
     {{35, -1, -1, 35, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {28, 28, 28, 28, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {3856, {3424, 1072, 2704, 1168},
     {{-1, -1, -1, -1, -1, -1, -1, -1, 6, 25},
      {6, 6, 6, 28, -1, -1, -1, -1, -1, -1},
      {11, 11, 11, -1, 6, -1, -1, -1, -1, -1},
      {28, 28, 28, -1, -1, -1, -1, -1, -1, -1}}},
    {3904, {736, 832, 928, 1024},
     {{12, 12, 12, -1, 28, -1, -1, -1, -1, -1},
      {28, 28, 28, 12, 31, -1, -1, -1, -1, -1},
      {25, 25, 25, 28, -1, -1, -1, -1, -1, -1},
      {29, 31, 29, -1, -1, -1, -1, -1, -1, -1}}},
    {3952, {3136, 496, 2416, 592},
     {{-1, -1, -1, -1, -1, 33, -1, -1, -1, -1},
      {11, 11, 11, 11, -1, -1, -1, -1, -1, -1},
      {8, 8, 8, -1, 8, -1, -1, -1, -1, -1},
      {33, -1, -1, 33, 33, -1, -1, -1, -1, -1}}},
    {4000, {1120, 1216, 1312, 1408},
     {{29, 29, 29, 12, -1, -1, -1, -1, -1, -1},
      {31, 31, 31, -1, -1, -1, -1, -1, -1, -1},
      {12, 12, 12, -1, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {4048, {3376, 1840, 2656, 1936},
     {{27, 27, 27, 27, -1, -1, -1, -1, -1, 5},
      {28, 28, 28, 28, -1, -1, -1, -1, -1, -1},
      {28, 28, 28, -1, -1, -1, -1, -1, -1, -1},
      {28, 28, 28, -1, -1, -1, -1, -1, -1, -1}}},
    {4096, {1504, 1600, 1696, 1792},
     {{12, 12, 12, 12, -1, -1, -1, -1, -1, -1},
      {34, 11, 11, -1, -1, -1, -1, -1, -1, -1},
      {11, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {4144, {3232, 688, 2512, 784},
     {{29, 29, 29, 29, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {12, 12, 12, 12, -1, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
    {4192, {2272, 2368, 2464, 2560},
     {{28, -1, 28, 28, -1, -1, -1, -1, -1, 34},
      {28, 28, 28, 6, 34, -1, -1, -1, -1, 5},
      {3, 3, 3, -1, 3, 28, -1, -1, -1, -1},
      {6, 6, 6, 34, -1, -1, -1, -1, -1, -1}}},
    {4240, {3184, 1648, 2992, 1744},
     {{11, 11, 11, 27, -1, -1, -1, -1, 11, 28},
      {27, 27, 27, 11, -1, -1, -1, -1, -1, -1},
      {28, 28, 28, 28, -1, -1, -1, -1, -1, -1},
      {13, 13, 13, -1, -1, -1, -1, -1, -1, -1}}},
    {4288, {1888, 1984, 2080, 2176},
     {{-1, -1, -1, -1, -1, -1, -1, -1, 5, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
      {5, 5, 5, 5, 5, -1, -1, -1, -1, -1},
      {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}}},
};
// By car id (-1 none).
constexpr int8_t kAeroPictureTableOfCar[23] = {0, 2,  -1, -1, 10, 4,  14, 6,  12, -1, 8, 16,
                                               1, 3,  5,  7,  9,  11, -1, 13, -1, 15, 17};

// TuningScreen::AeroPartValue: the picture (a texture entry, -1 none) of aero item `item`
// in row `row` for the garage car (cars 2, 3, 9, 18, 20 and past 22 have none). The
// original builds every car's tables on its 4400-byte frame and reads them unchecked; so
// does this, so out-of-range rows and items read the same frame words.
int32_t AeroPartPicture(Guest& g, const TuningScreen* screen, int32_t row, int32_t item) {
  guest::StackFrame frame(g.ctx, 4400);
  auto word = [](uint32_t address) { return reinterpret_cast<u32_be*>(guest::Host(address)); };
  for (const AeroPictureTable& table : kAeroPictureTables) {
    for (int k = 0; k < 4; k++) {
      for (int j = 0; j < 10; j++) {
        *word(frame.Local(table.rows_at[k] + 4u * j)) = uint32_t(int32_t(table.rows[k][j]));
      }
      *word(frame.Local(table.at + 4u * k)) = frame.Local(table.rows_at[k]);
    }
    for (int k = 4; k < 10; k++) {
      *word(frame.Local(table.at + 4u * k)) = 0;
    }
  }
  // An addon car shows its base car's (its aero parts are the base's).
  const uint32_t car_id =
      uint32_t(CarBaseId(int32_t(uint32_t(reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id))));
  if (car_id > 22 || kAeroPictureTableOfCar[car_id] == -1) {
    return -1;
  }
  const uint32_t pointers = frame.Local(kAeroPictureTables[kAeroPictureTableOfCar[car_id]].at);
  const uint32_t row_words = *word(pointers + uint32_t(row) * 4);
  return int32_t(uint32_t(*word(row_words + uint32_t(item) * 4)));
}

// The times the menus' intro animations draw their lists at.
constexpr float kTabsTime = 2.0f;  // 0x820021A8
constexpr float kMenuTime = 6.0f;  // 0x82002C90
constexpr float kMainMenuTime = 8.0f;  // 0x82000C44
constexpr float kLateMenuTime = 12.0f;  // 0x82002C5C
constexpr float kMeterRow4Y = 200.0f;  // 0x8200275C

// UiMovie::NamedAnimationTime is `time`.
bool NamedAnimationAt(Guest& g, UiMovie* movie, int32_t named, float time) {
  g.ctx.f1.f64 = UiMovieNamedAnimationTime(movie, named);  // UiMovie::NamedAnimationTime
  return g.ctx.f1.f64 == double(time);
}

// UiMovie::AnimationTime of the live scene's `animation` is `time`.
bool AnimationAt(Guest& g, UiMovie* movie, int32_t animation, float time) {
  g.ctx.f1.f64 = UiMovieAnimationTime(movie, -1, animation);  // UiMovie::AnimationTime
  return g.ctx.f1.f64 == double(time);
}

// A scene's animation restarted (with the next) and looped.
void ReplayLooped(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  UiMovieFinish(g, movie, scene, animation);
  UiMoviePlay(g, movie, scene, animation, 1u, 0u, 0u, 0u);
  UiMovieLoop(movie, scene, animation);
}

// A named animation restarted (with the next) and looped.
void ReplayNamedLooped(Guest& g, UiMovie* movie, int32_t named) {
  Replay(g, movie, named, 1);
  LoopNamed(movie, named);
}

// Scene 27's rows 5 to 14 hidden, and uncolored when `uncolor`.
void HideMenuRows(Guest& g, UiMovie* movie, bool uncolor) {
  for (int32_t row = 5; row < 15; row++) {
    SetNodeVisible(movie, 27, row, 0);
    if (uncolor) {
      SetNodeColor(g, movie, 27, row, 0);
    }
  }
}

// Scene 27's row `row` shown with `string`.
void ShowMenuRow(Guest& g, UiMovie* movie, int32_t row, uint32_t string) {
  SetNodeVisible(movie, 27, row, 1);
  SetText(g, movie, 27, uint32_t(row), string);
}

// A list's (scene `scene`'s node `index`) rows 5 to 14 hidden, its cursor (child 0) put at
// `row`; returns the list.
MovieNode* ResetList(UiMovie* movie, int32_t scene, int32_t index, int32_t row) {
  ChildNode(FindNode(movie, scene, index), 0)->y = float(row) * kRowHeight;
  for (uint32_t child = 5; child < 15; child++) {
    ChildNode(FindNode(movie, scene, index), child)->visible = 0;
  }
  return FindNode(movie, scene, index);
}

// List row `child` shown with `string` and one argument word.
MovieNode* ShowListRow(Guest& g, UiMovie* movie, MovieNode* list, uint32_t child,
                       uint32_t string, uint32_t argument = 0) {
  MovieNode* row = ChildNode(list, child);
  row->visible = 1;
  UiMovieSetNodeText(g, movie, row, string, argument, 0u, 0u, 0u, 0u);
  return row;
}

// The wheel brand tabs (state 16), once 1007 reaches its tabs' time or 62 its menu's: the
// four tabs from the list's offset named (377, then 1184 plus the brand, from a table on
// the frame read unchecked) and the cursor's tab animation restarted and looped.
void RefreshBrandTabs(Guest& g, TuningScreen* screen, UiMovie* movie,
                      const guest::StackFrame& frame) {
  if (!NamedAnimationAt(g, movie, 1007, kTabsTime) && !NamedAnimationAt(g, movie, 62, kMenuTime)) {
    return;
  }
  const int32_t offset = screen->brand_list_offset;
  *At<guest::be<int64_t>>(frame.Local(80)) = offset;  // The conversion's doubleword, as left.
  ResetList(movie, 1, 9, offset);
  const uint32_t names = WriteBrandNames(frame);
  for (int32_t tab = 0; tab < 4; tab++) {
    MovieNode* row = ChildNode(FindNode(movie, 1, 9), uint32_t(5 + tab));
    row->visible = 1;
    const uint32_t index = uint32_t(screen->wheel_brand - screen->brand_list_offset + tab);
    SetNodeText(g, movie, row, BrandNameAt(names, index));
  }
  ReplayNamedLooped(g, movie, screen->brand_list_offset + 20);
}

// The wheel part menu (state 15: both, the front, the rear), once 964 or 1008 reaches its
// menu's time or the command is to end: rows 197 to 199 and the cursor's animation
// restarted and looped; with 1008 there and brand row 11, 71 restarted.
void RefreshWheelParts(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!NamedAnimationAt(g, movie, 964, kMenuTime) && !NamedAnimationAt(g, movie, 1008, kMenuTime) &&
      screen->unknown_9720 != 1) {
    return;
  }
  FindNode(movie, 27, 0)->y = float(int32_t(screen->wheel_part)) * kRowHeight;
  for (int32_t row = 5; row < 15; row++) {
    SetNodeVisible(movie, 27, row, 0);
  }
  for (int32_t row = 5; row < 8; row++) {
    ShowMenuRow(g, movie, row, uint32_t(row + 192));
  }
  ReplayNamedLooped(g, movie, screen->wheel_part + 389);
  if (NamedAnimationAt(g, movie, 1008, kMenuTime) && screen->wheel_brand == 11) {
    Replay(g, movie, 71, 1);
  }
}

// The aero list's line `line` (scene 27's row 5 plus it) shown with its item's name (203
// plus the item: the cursor's item less its row, plus the line), grayed when not available.
void ShowAeroRow(Guest& g, TuningScreen* screen, UiMovie* movie, int32_t line) {
  const int32_t row = line + 5;
  SetNodeVisible(movie, 27, row, 1);
  const uint32_t item = screen->item - screen->unknown_25100 + uint32_t(line);
  SetText(g, movie, 27, uint32_t(row), item + 203);
  const uint32_t available =
      screen->category == 4
          ? uint32_t(*guest::Element<u32_be>(AddressOf(screen->aero_available), item))
          : 1;
  if (available == 0) {
    SetNodeColor(g, movie, 27, row, 2);
  }
}

// A category's item list (state 4), once the live scene's animation 1 or 2, or one of the
// named 966, 1004, 972 to 975 and 982, reaches its menu's time, or the command is to end:
// the cursor (the aero list's row, else the item) and, but for the body, the rows named by
// category (aero's at most eight from its list's top, grayed when not available); the
// cursor's animation restarted and looped (aero's not while item 9 is fitted and the
// list's row is 0).
void RefreshItems(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!AnimationAt(g, movie, 1, kMenuTime) && !AnimationAt(g, movie, 2, kMenuTime)) {
    bool shown = false;
    for (int32_t named : {966, 1004, 972, 973, 974, 975, 982}) {
      if (NamedAnimationAt(g, movie, named, kMenuTime)) {
        shown = true;
        break;
      }
    }
    if (!shown && screen->unknown_9720 != 1) {
      return;
    }
  }
  MovieNode* cursor = FindNode(movie, 27, 0);
  cursor->y = float(screen->category == 4 ? int32_t(screen->unknown_25100) : int32_t(screen->item)) *
              kRowHeight;
  if (screen->category != 2) {
    HideMenuRows(g, movie, true);
    for (int32_t row = 5; row - 5 < int32_t(screen->item_count); row++) {
      const int32_t line = row - 5;
      switch (uint32_t(screen->category)) {
        case 0:
          ShowMenuRow(g, movie, row, uint32_t(row + 183));
          break;
        case 1:
          ShowMenuRow(g, movie, row, uint32_t(row + 187));
          break;
        case 3:
          ShowMenuRow(g, movie, row, uint32_t(row + 192));
          break;
        case 4:
          if (line < 8) {
            ShowAeroRow(g, screen, movie, line);
          }
          break;
        case 5:
          ShowMenuRow(g, movie, row, uint32_t(row + 208));
          break;
        case 6:
          ShowMenuRow(g, movie, row, uint32_t(row + 230));
          break;
      }
    }
  }
  if (screen->category != 4) {
    ReplayLooped(g, movie, 27, screen->item + 2);
  } else if (screen->parts.aero_9_current == 0 || screen->unknown_25100 != 0) {
    ReplayLooped(g, movie, 27, int32_t(screen->unknown_25100) + 2);
  }
}

// The category list (state 3), once the live scene's animation 0 reaches the main menu's
// time, or 966, 967 or 973 their menu's, or the command is to end: rows 181 to 187 and the
// cursor's animation restarted and looped.
void RefreshCategories(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!AnimationAt(g, movie, 0, kMainMenuTime) && !NamedAnimationAt(g, movie, 966, kMenuTime) &&
      !NamedAnimationAt(g, movie, 967, kMenuTime) && !NamedAnimationAt(g, movie, 973, kMenuTime) &&
      screen->unknown_9720 != 1) {
    return;
  }
  FindNode(movie, 27, 0)->y = float(int32_t(screen->category)) * kRowHeight;
  HideMenuRows(g, movie, true);
  for (int32_t row = 5; row < 12; row++) {
    ShowMenuRow(g, movie, row, uint32_t(row + 176));
  }
  ReplayLooped(g, movie, 27, screen->category + 2);
}

// The inch-up list (state 17), once 61 reaches its menu's time or the command ends: the
// stock row (377) and one row per inch-up (455 with its number), the cursor's animation
// restarted and looped, 71 restarted on brand row 11.
void RefreshInchUps(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!NamedAnimationAt(g, movie, 61, kMenuTime) && screen->unknown_9724 != 1) {
    return;
  }
  ResetList(movie, 1, 9, screen->picked_inch_up);
  ShowListRow(g, movie, FindNode(movie, 1, 9), 5, 377);
  for (int32_t inch = 1; inch < int32_t(screen->unknown_25232[0] + 1); inch++) {
    ShowListRow(g, movie, FindNode(movie, 1, 9), uint32_t(inch + 5), 455, uint32_t(inch));
  }
  ReplayNamedLooped(g, movie, screen->picked_inch_up + 20);
  if (screen->wheel_brand == 11) {
    Replay(g, movie, 71, 1);
  }
  screen->unknown_9724 = 0;
}

// The meter or accessory slot list (states 57 and 58), once 143 reaches its menu's time:
// slots 247 1 to 3 and 246 1 and 2, each grayed when interior item 3's meter page has it
// unavailable; the cursor's animation restarted and looped.
void RefreshMeterSlots(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!NamedAnimationAt(g, movie, 143, kMenuTime)) {
    return;
  }
  MovieNode* list = ResetList(movie, 2, 0, int32_t(screen->unknown_33576[0]));
  static constexpr uint32_t kLabels[5][2] = {{247, 1}, {247, 2}, {247, 3}, {246, 1}, {246, 2}};
  for (uint32_t slot = 0; slot < 5; slot++) {
    MovieNode* row = ChildNode(list, 5 + slot);
    row->visible = 1;
    const bool meter_page =
        screen->category == 6 && screen->item == 3 && screen->interior_3_mode == 1;
    if ((meter_page ? uint32_t(screen->slot_available[slot]) : 1) == 0) {
      UiMovieSetColor(row, 2u);  // UiMovie::SetColor
    }
    UiMovieSetNodeText(g, movie, row, kLabels[slot][0], kLabels[slot][1], 0u, 0u, 0u,
           0u);  // UiMovie::SetNodeText
  }
  ReplayNamedLooped(g, movie, int32_t(screen->unknown_33576[0]) + 74);
}

// The meter row list (state 56), once 1005 reaches its menu's time or 144 its late time, or
// the command is to end: rows 239 to 242 and 245 (row 4, the cursor's at 200), the row's
// animation (79 for row 4) restarted and looped; the end flag kept only on row 4.
void RefreshMeterRows(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!NamedAnimationAt(g, movie, 1005, kMenuTime) &&
      !NamedAnimationAt(g, movie, 144, kLateMenuTime) && screen->unknown_9720 != 1) {
    return;
  }
  ChildNode(FindNode(movie, 2, 0), 0)->y =
      screen->unknown_33564 == 4 ? kMeterRow4Y : float(screen->unknown_33564) * kRowHeight;
  for (uint32_t child = 5; child < 15; child++) {
    ChildNode(FindNode(movie, 2, 0), child)->visible = 0;
  }
  MovieNode* list = FindNode(movie, 2, 0);
  static constexpr uint32_t kRows[5][2] = {{5, 239}, {6, 240}, {7, 241}, {8, 242}, {10, 245}};
  for (const auto& [child, string] : kRows) {
    ShowListRow(g, movie, list, child, string);
  }
  ReplayNamedLooped(g, movie, screen->unknown_33564 == 4 ? 79 : screen->unknown_33564 + 74);
  if (screen->unknown_9720 != 0) {
    screen->unknown_9720 = screen->unknown_33564 == 4 ? 1 : 0;
  }
}

// Interior item 3's two choices (state 53, accessory or meter), once 1001 or 1003 reaches
// its menu's time or 1006 its late time, or the command is to end: rows 243 and 244 and the
// cursor's animation restarted and looped.
void RefreshInteriorChoices(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!NamedAnimationAt(g, movie, 1001, kMenuTime) && !NamedAnimationAt(g, movie, 1003, kMenuTime) &&
      !NamedAnimationAt(g, movie, 1006, kLateMenuTime) && screen->unknown_9720 != 1) {
    return;
  }
  for (int32_t row = 5; row < 15; row++) {
    SetNodeVisible(movie, 27, row, 0);
  }
  ShowMenuRow(g, movie, 5, 243);
  ShowMenuRow(g, movie, 6, 244);
  FindNode(movie, 27, 0)->y = float(screen->interior_3_mode) * kRowHeight;
  ReplayLooped(g, movie, 27, screen->interior_3_mode + 2);
}

// TuningScreen::RefreshMenu: the shop's lists (re)drawn as their intro animations reach
// them, by state: 3 the categories, 4 a category's items, 15 the wheel parts, 16 the brand
// tabs, 17 the inch-ups, 53 interior item 3's choices, 56 the meter rows, 57 and 58 the
// slots.
void RefreshMenu(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 240);
  UiMovie* movie = FindMovie(kTuningMovie);
  switch (screen->state) {
    case 3:
      RefreshCategories(g, screen, movie);
      break;
    case 4:
      RefreshItems(g, screen, movie);
      break;
    case 15:
      RefreshWheelParts(g, screen, movie);
      break;
    case 16:
      RefreshBrandTabs(g, screen, movie, frame);
      break;
    case 17:
      RefreshInchUps(g, screen, movie);
      break;
    case 53:
      RefreshInteriorChoices(g, screen, movie);
      break;
    case 56:
      RefreshMeterRows(g, screen, movie);
      break;
    case 57:
    case 58:
      RefreshMeterSlots(g, screen, movie);
      break;
  }
}

// TuningScreen::Refresh's steps.

namespace {

// The car's numbers in the stats panel (scene 18), as SetCarStats sets them.
void ShowCarNumbers(Guest& g, TuningScreen* screen, UiMovie* movie) {
  SetText(g, movie, 18, 7, kNumberString, uint32_t(int32_t(screen->shown_displacement)));
  SetText(g, movie, 18, 8, kNumberString, units::ShownWeight(uint32_t(int32_t(screen->shown_weight))));
  SetText(g, movie, 18, 11, kNumberString, units::ShownPower(uint32_t(int32_t(screen->shown_power))));
  // The torque goes in f1 and, as its bits, in r7.
  const double torque = float(units::ShownTorque(float(screen->shown_torque)));
  g.ctx.f1.f64 = torque;
  SetText(g, movie, 18, 12, 437, std::bit_cast<uint64_t>(torque));
  SetText(g, movie, 18, 9, 439);
  SetText(g, movie, 18, 10, 441);
  SetText(g, movie, 18, 13, 438);
  SetText(g, movie, 18, 14, 440);
}

// What every state shows: the header (the player's name, money, day, weekday), the button
// bar, the menu's choice equipped and the car's numbers, the price line (node 19, shown
// but on the brand page), the tire marks (but on aero item 4's pages, states 7 to 11),
// nodes 20, 17 and 0 hidden, the camera and the stand's preview, and the stand's lights
// (on for aero item 6 in states 6 and 9 to 11).
void ShowShopFrame(Guest& g, TuningScreen* screen, UiMovie* movie) {
  UiMovieSetChildNameText(g, movie, 9, 6, AddressOf(screen->save_copy));
  UiMovieSetNumberText(g, movie, 9, 9, uint32_t(int32_t(screen->money)));
  SetText(g, movie, 9, 13, kNumberString, uint32_t(int32_t(screen->day)));
  SetNodeTexture(g, movie, 9, 11, uint32_t(int32_t(screen->weekday)));
  SetNodeVisible(movie, 8, 1, 1);
  SetNodeVisible(movie, 8, 2, 0);
  SetNodeVisible(movie, 8, 10, 0);
  SetNodeTexture(g, movie, 8, 6, 1);
  SetNodeTexture(g, movie, 8, 7, 1);
  EquipChoice(screen);
  SetCarStats(g, screen);
  ShowCarNumbers(g, screen, movie);
  if (screen->state != 16) {
    SetNodeVisible(movie, -1, 19, 1);
  }
  HideNode19(g, screen);
  SetText(g, movie, 19, 4, 528);
  SetText(g, movie, 19, 2, 9, uint32_t(GetPrice(screen)));
  SetText(g, movie, 19, 3, 436);
  const int32_t state = screen->state;
  const bool aero_4 = screen->category == 4 && screen->item == 4;
  if (!(state >= 7 && state <= 11 && aero_4)) {
    ShowTireMarks(g, screen);
  }
  SetNodeVisible(movie, -1, 20, 0);
  SetNodeVisible(movie, -1, 17, 0);
  SetNodeVisible(movie, -1, 0, 0);
  PickCameraPreset(g, screen);
  PreviewItem(g, screen);
  const int32_t lit_state = screen->state;
  const bool lights = (lit_state == 6 || lit_state == 9 || lit_state == 10 || lit_state == 11) &&
                      screen->category == 4 && screen->item == 6;
  GarageStageSetLightsOn(g, Stand(), lights ? 1u : 0u);  // GarageStage::SetLightsOn
}

// The page header's second picture for a category's item: power 8, power train 12, tires
// 17, aero 20, exterior 30 and interior 38 plus the item, body 3; none past interior.
std::optional<uint32_t> ItemHeaderPicture(const TuningScreen* screen) {
  const uint32_t item = screen->item;
  switch (uint32_t(screen->category)) {
    case 0: return item + 8;
    case 1: return item + 12;
    case 2: return 3u;
    case 3: return item + 17;
    case 4: return item + 20;
    case 5: return item + 30;
    case 6: return item + 38;
    default: return std::nullopt;
  }
}

// A list's scroll arrows (nodes 25, more below, and 26, more above) by its first shown
// entry and its last entry (eight rows shown).
void ShowScrollArrows(UiMovie* movie, int32_t first_shown, int32_t last) {
  if (first_shown == 0) {
    SetNodeVisible(movie, -1, 25, 1);
    SetNodeVisible(movie, -1, 26, 0);
    return;
  }
  SetNodeVisible(movie, -1, 25, first_shown + 7 == last ? 0 : 1);
  SetNodeVisible(movie, -1, 26, 1);
}

void HideScrollArrows(UiMovie* movie) {
  SetNodeVisible(movie, -1, 25, 0);
  SetNodeVisible(movie, -1, 26, 0);
}

// UiMovie::SetColor (2 grays a row, 0 clears it).
void SetRowColor(Guest& g, UiMovie* movie, MovieNode* row, uint32_t color) {
  UiMovieSetColor(row, color);  // UiMovie::SetColor
}

// UiMovie::SetNodeText with one argument word.
void SetRowText(Guest& g, UiMovie* movie, MovieNode* row, uint32_t string, int32_t argument) {
  UiMovieSetNodeText(g, movie, row, string, argument, 0u, 0u, 0u, 0u);
}

// Scene `scene`'s list (node 1) row `child` hidden and uncolored.
void ClearListRow(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  MovieNode* row = ChildNode(FindNode(movie, scene, 1), child);
  row->visible = 0;
  SetRowColor(g, movie, row, 0);
}

// Scene `scene`'s list row `child` shown, grayed when choice `choice` isn't available.
MovieNode* ShowChoiceRow(Guest& g, TuningScreen* screen, UiMovie* movie, int32_t scene,
                         uint32_t child, uint32_t choice) {
  MovieNode* row = ChildNode(FindNode(movie, scene, 1), child);
  row->visible = 1;
  if (IsItemAvailable(screen, choice) == 0) {
    SetRowColor(g, movie, row, 2);
  }
  return row;
}

// Scene `scene`'s list row `child` shown with `string`.
void ShowLabelRow(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string) {
  MovieNode* row = ChildNode(FindNode(movie, scene, 1), child);
  row->visible = 1;
  SetNodeText(g, movie, row, string);
}

// The choice marks (scene `scene`'s node 0, children 15 to 24 and 26 to 35) hidden.
void HideChoiceMarks(UiMovie* movie, int32_t scene) {
  for (uint32_t child = 26; child < 36; child++) {
    MovieNode* marks = FindNode(movie, scene, 0);
    ChildNode(marks, child - 11)->visible = 0;
    ChildNode(marks, child)->visible = 0;
  }
}

// Row `row`'s choice marks shown: its owned picture (child 38 plus twice the row) by
// GetChoiceFlag of `choice` (entry 0 owned, else 1).
void ShowChoiceMark(TuningScreen* screen, UiMovie* movie, int32_t scene, uint32_t row,
                    uint32_t choice) {
  MovieNode* marks = FindNode(movie, scene, 0);
  ChildNode(marks, row + 15)->visible = 1;
  auto* owned = reinterpret_cast<MoviePicture*>(ChildNode(marks, 38 + 2 * row));
  owned->texture_entry = GetChoiceFlag(screen, choice) != 0 ? 0 : 1;
  ChildNode(marks, row + 26)->visible = 1;
}

// The first `count` rows' marks, the choices from 0.
void ShowChoiceMarks(TuningScreen* screen, UiMovie* movie, int32_t scene,
                     int32_t count) {
  for (uint32_t row = 0; int32_t(row) < count; row++) {
    ShowChoiceMark(screen, movie, scene, row, row);
  }
}

// Node 17 (the part's picture) shown with aero row `row`'s picture of the item; hidden
// (its entry 0) where the car has none.
void ShowAeroPicture(Guest& g, TuningScreen* screen, UiMovie* movie, int32_t row) {
  SetNodeVisible(movie, -1, 17, 1);
  auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(FindNode(movie, -1, 17), 0));
  const int32_t entry = AeroPartPicture(g, screen, row, screen->item);
  if (entry == -1) {
    SetNodeVisible(movie, -1, 17, 0);
    picture->texture_entry = 0;
  } else {
    picture->texture_entry = uint32_t(entry);
  }
}

// Aero item 4's picture by its type (none for type 0).
void ShowBonnetPicture(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (screen->type == 0) {
    SetNodeVisible(movie, -1, 17, 0);
  } else {
    ShowAeroPicture(g, screen, movie, int32_t(screen->type) - 1);
  }
}

// The category list (state 3): the header's pictures (the first the category's, 0 on the
// first run), the arrows and price line hidden, help 597 plus the category.
void RefreshCategoryPage(Guest& g, TuningScreen* screen, UiMovie* movie) {
  SetNodeTexture(g, movie, 3, 1,
                 screen->unknown_9716 != 0 ? 0 : uint32_t(screen->category + 1));
  SetNodeTexture(g, movie, 3, 2, 0);
  SetNodeVisible(movie, -1, 25, 0);
  SetNodeVisible(movie, -1, 26, 0);
  SetNodeVisible(movie, -1, 19, 0);
  SetPageHelp(g, movie, 10, uint32_t(screen->category + 597));
}

// A category's item list (state 4): the header's pictures (the item's, 0 on the first
// run; the category's); outside the first run, once the live scene's animations 1 and 2
// have stopped, aero's rows redrawn (at most eight from its list's top, grayed when not
// available); aero's scroll arrows, the price line hidden, the help by category and item
// (aero's 858 for item 9 and 861 for the others when not available).
void RefreshItemPage(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (screen->unknown_9716 != 0) {
    SetNodeTexture(g, movie, 3, 1, 0);
  } else if (const auto picture = ItemHeaderPicture(screen)) {
    SetNodeTexture(g, movie, 3, 1, *picture);
  }
  SetNodeTexture(g, movie, 3, 2, uint32_t(screen->category + 1));
  if (screen->unknown_9716 == 0 && AnimationAt(g, movie, 2, kMinusOne) &&
      screen->category == 4 && AnimationAt(g, movie, 1, kMinusOne) &&
      AnimationAt(g, movie, 2, kMinusOne)) {
    HideMenuRows(g, movie, true);
    for (int32_t line = 0; line < int32_t(screen->item_count); line++) {
      if (line < 8) {
        ShowAeroRow(g, screen, movie, line);
      }
    }
  }
  if (screen->category == 4) {
    ShowScrollArrows(movie, int32_t(screen->item) - int32_t(screen->unknown_25100), 9);
  } else {
    HideScrollArrows(movie);
  }
  SetNodeVisible(movie, -1, 19, 0);
  const uint32_t item = screen->item;
  std::optional<uint32_t> help;
  switch (uint32_t(screen->category)) {
    case 0: help = item + 604; break;
    case 1: help = item + 608; break;
    case 3: help = item + 613; break;
    case 4:
      if (*guest::Element<u32_be>(AddressOf(screen->aero_available), item) != 0) {
        help = item + 616;
      } else {
        help = item == 9 ? 858 : 861;
      }
      break;
    case 5: help = item + 638; break;
    case 6: help = item + 646; break;
  }
  SetPageHelp(g, movie, 10, help);
}

// A level list (scene `scene`'s list): the stock row (377), the numbered levels (379)
// and the last level (378, child `last_child`), each grayed when not available.
// An addon part's row (game/tuning_addons.h): its name, else its number.
void SetAddonRowText(Guest& g, TuningScreen* screen, UiMovie* movie, MovieNode* row, uint32_t choice) {
  if (const std::optional<uint32_t> name = tuning_addons::NameString(screen, choice)) {
    SetNodeText(g, movie, row, *name);
  } else {
    SetRowText(g, movie, row, 379, int32_t(choice));
  }
}

// The item's addon parts follow its last stock level, each a row of its own.
void ShowLevelList(Guest& g, TuningScreen* screen, UiMovie* movie, int32_t scene,
                   uint32_t last_child) {
  const int32_t addons = int32_t(tuning_addons::PartsOf(screen).size());
  const int32_t stock = int32_t(screen->level_count) - addons;
  SetNodeText(g, movie, ShowChoiceRow(g, screen, movie, scene, 5, 0), 377);
  for (int32_t level = 1; level < stock - 1; level++) {
    MovieNode* row = ShowChoiceRow(g, screen, movie, scene, uint32_t(level + 5), uint32_t(level));
    SetRowText(g, movie, row, 379, level);
  }
  const uint32_t last = uint32_t(stock - 1);
  SetNodeText(g, movie, ShowChoiceRow(g, screen, movie, scene, last_child, last), 378);
  for (int32_t level = stock; level < int32_t(screen->level_count); level++) {
    MovieNode* row = ShowChoiceRow(g, screen, movie, scene, uint32_t(level + 5), uint32_t(level));
    SetAddonRowText(g, screen, movie, row, uint32_t(level));
  }
}

// The first level shown in a scrolled level list (the level less the cursor's row).
int32_t FirstShownLevel(const TuningScreen* screen) {
  return int32_t(screen->level - screen->unknown_25100);
}

// Power item 0's eight shown levels: stock (377), 1 to 8 (379) and full (378, level 9),
// each with its number.
void ShowPowerLevels(Guest& g, TuningScreen* screen, UiMovie* movie) {
  for (int32_t line = 0; line < 8; line++) {
    const int32_t level = FirstShownLevel(screen) + line;
    MovieNode* row = ShowChoiceRow(g, screen, movie, 28, uint32_t(line + 5), uint32_t(level));
    if (level >= 10 && tuning_addons::PartOfChoice(screen, uint32_t(level))) {
      SetAddonRowText(g, screen, movie, row, uint32_t(level));  // an addon engine part
      continue;
    }
    SetRowText(g, movie, row, level == 0 ? 377 : level == 9 ? 378 : 379, level);
  }
}

// Power train item 4's eight shown levels, labeled from a table (stock, then 384 to 389,
// some with a number); none past level 9.
void ShowTrainLevels(Guest& g, TuningScreen* screen, UiMovie* movie) {
  static constexpr uint32_t kLabels[10][2] = {{377, 0}, {384, 1}, {384, 2}, {385, 0}, {386, 1},
                                              {386, 2}, {387, 0}, {388, 1}, {388, 2}, {389, 0}};
  for (int32_t line = 0; line < 8; line++) {
    const uint32_t level = uint32_t(FirstShownLevel(screen) + line);
    MovieNode* row = ShowChoiceRow(g, screen, movie, 28, uint32_t(line + 5), level);
    if (level <= 9) {
      SetRowText(g, movie, row, kLabels[level][0], int32_t(kLabels[level][1]));
    }
  }
}

// A scrolled level list's marks: the current choice's mark (child 2) at its row, shown
// while within the eight rows; the eight rows' marks.
void ShowScrolledLevelMarks(TuningScreen* screen, UiMovie* movie) {
  auto current_row = [screen] {
    return int32_t(uint32_t(GetCurrentChoice(screen)) - uint32_t(FirstShownLevel(screen)));
  };
  MovieNode* current = ChildNode(FindNode(movie, 28, 0), 2);
  current->y = float(current_row()) * kRowHeight;
  current->visible = current_row() > 7 ? 0 : 1;
  for (uint32_t row = 0; row < 8; row++) {
    ShowChoiceMark(screen, movie, 28, row, uint32_t(FirstShownLevel(screen)) + row);
  }
}

// A whole level list past ten rows (addon parts; game/tuning_addons.h): eight
// rows from the window's first level, labeled as ShowLevelList labels them
// (stock 377, the numbered levels 379, the last stock level 378, then the
// addon parts' names).
void ShowScrolledLevelList(Guest& g, TuningScreen* screen, UiMovie* movie) {
  const int32_t addons = int32_t(tuning_addons::PartsOf(screen).size());
  const int32_t stock = int32_t(screen->level_count) - addons;
  for (int32_t line = 0; line < 8; line++) {
    const int32_t level = FirstShownLevel(screen) + line;
    if (level < 0 || level >= int32_t(screen->level_count)) {
      continue;
    }
    MovieNode* row = ShowChoiceRow(g, screen, movie, 28, uint32_t(line + 5), uint32_t(level));
    if (level >= stock) {
      SetAddonRowText(g, screen, movie, row, uint32_t(level));
    } else if (level == 0) {
      SetNodeText(g, movie, row, 377);
    } else if (level == stock - 1) {
      SetNodeText(g, movie, row, 378);
    } else {
      SetRowText(g, movie, row, 379, level);
    }
  }
}

// An aero type list past ten rows (addon parts): eight rows from the window's
// first type (the type less type_list_row), labeled as ShowTypeRows labels
// them, and their marks.
void ShowScrolledTypeRows(Guest& g, TuningScreen* screen, UiMovie* movie) {
  const int32_t first = int32_t(screen->type) - int32_t(uint32_t(screen->type_list_row));
  const bool item_3 = screen->item == 3;
  const bool sixth = item_3 && screen->has_sixth_type != 0;
  for (int32_t line = 0; line < 8; line++) {
    const int32_t type = first + line;
    if (type < 0 || type >= int32_t(screen->type_count)) {
      continue;
    }
    MovieNode* row;
    if (item_3) {  // the original shows item 3's rows without graying them
      row = ChildNode(FindNode(movie, 28, 1), uint32_t(line + 5));
      row->visible = 1;
    } else {
      row = ShowChoiceRow(g, screen, movie, 28, uint32_t(line + 5), uint32_t(type));
    }
    if (tuning_addons::PartOfChoice(screen, uint32_t(type))) {
      SetAddonRowText(g, screen, movie, row, uint32_t(type));
    } else if (type == 0) {
      SetNodeText(g, movie, row, screen->item == 9 ? 376 : 377);
    } else if (sixth && type == 1) {
      SetNodeText(g, movie, row, 376);
    } else {
      SetRowText(g, movie, row, 380, sixth ? type - 1 : type);
    }
  }
}

void ShowScrolledTypeMarks(TuningScreen* screen, UiMovie* movie) {
  const uint32_t first = uint32_t(screen->type) - uint32_t(screen->type_list_row);
  for (uint32_t row = 0; row < 8; row++) {
    ShowChoiceMark(screen, movie, 28, row, first + row);
  }
}

// The level help: 858 when the level isn't available; else by category and item (power
// item 0's and 1's by the car's price class), the level added.
std::optional<uint32_t> LevelHelp(const TuningScreen* screen) {
  const uint32_t level = screen->level;
  if (IsItemAvailable(screen, level) == 0) {
    return 858;
  }
  if (const auto addon = tuning_addons::HelpString(screen, level)) {
    return *addon;  // an addon part's own help, else none
  }
  const uint32_t item = screen->item;
  const int32_t price_class = screen->parts.price_class;
  switch (screen->category) {
    case 0:
      if (item == 0) {
        switch (price_class) {
          case 0: return level + 650;
          case 1: return level + 665;
          case 2: return level + 680;
          case 3: return level + 690;
          case 4: return level < 5 ? level + 650 : level + 655;
        }
      } else if (item == 1) {
        if (price_class == 0) {
          return level + 705;
        }
        if (price_class == 1) {
          return level + 712;
        }
      } else if (item == 2) {
        return level + 722;
      } else if (item == 3) {
        return 730;
      }
      return std::nullopt;
    case 1:
      switch (item) {
        case 0: return level + 731;
        case 1: return level + 738;
        case 2: return level + 745;
        case 3: return level + 752;
        case 4: return level + 760;
      }
      return std::nullopt;
    case 2: return level + 770;
    case 3: return level + 777;
    default: return std::nullopt;
  }
}

// The level page (state 5): on the first run the header's pictures (the category's, 0 for
// the body; the item's); the lists' rows (scene 28 for power, power train and body, 30
// for tires) cleared and their levels shown: power item 0 and power train item 4 scrolled
// (eight rows from the list's top), the others whole; their owned marks (the scrolled
// lists' current mark too); the scroll arrows past eight levels, node 20 for power items
// 0 to 2, the help by level.
void RefreshLevelPage(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (screen->unknown_9716 != 0) {
    SetNodeTexture(g, movie, 3, 1, screen->category == 2 ? 0 : uint32_t(screen->category + 1));
    if (const auto picture = ItemHeaderPicture(screen)) {
      SetNodeTexture(g, movie, 3, 2, *picture);
    }
  }
  for (uint32_t child = 5; child < 15; child++) {
    const int32_t category = screen->category;
    if (category == 0 || category == 1 || category == 2) {
      ClearListRow(g, movie, 28, child);
    }
    if (screen->category == 3) {
      ClearListRow(g, movie, 30, child);
    }
  }
  const int32_t category = screen->category;
  const uint32_t item = screen->item;
  const bool power_0 = category == 0 && item == 0;
  const bool train_4 = category == 1 && item == 4;
  const bool whole_28 = (category == 0 && item >= 1 && item <= 3) ||
                        (category == 1 && item <= 3) || category == 2;
  // A whole list past ten rows (addon parts) scrolls (game/tuning_addons.h).
  const bool scrolled_28 = whole_28 && tuning_addons::ScrollsLevels(screen);
  if (power_0) {
    ShowPowerLevels(g, screen, movie);
  } else if (scrolled_28) {
    ShowScrolledLevelList(g, screen, movie);
  } else if (whole_28) {
    ShowLevelList(g, screen, movie, 28, 11);
  } else if (train_4) {
    ShowTrainLevels(g, screen, movie);
  } else if (category == 3) {
    ShowLevelList(g, screen, movie, 30, 9);
  }
  if (category >= 0 && category <= 3) {
    HideChoiceMarks(movie, category == 3 ? 30 : 28);
  }
  if (power_0 || train_4 || scrolled_28) {
    ShowScrolledLevelMarks(screen, movie);
  } else if (whole_28) {
    ShowChoiceMarks(screen, movie, 28, screen->level_count);
  } else if (category == 3) {
    ShowChoiceMarks(screen, movie, 30, screen->level_count);
  }
  const int32_t count = screen->level_count;
  if (count > 8) {
    ShowScrollArrows(movie, FirstShownLevel(screen), count - 1);
  } else {
    HideScrollArrows(movie);
  }
  SetNodeVisible(movie, -1, 20, screen->category == 0 && screen->item <= 2 ? 1 : 0);
  SetPageHelp(g, movie, 10, LevelHelp(screen));
}

// The type lists drawn in scene 28: aero's, exterior items 2 and 3, interior items 0 to 2.
bool TypesInScene28(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const uint32_t item = screen->item;
  return category == 4 || (category == 5 && (item == 2 || item == 3)) ||
         (category == 6 && item <= 2);
}

// The type list's rows: power item 2's in scene 29 (stock, then 380 with the type's
// number); aero item 3's with the sixth type (stock, 376, then the numbered types from 1)
// or without it; the others in scene 28 (stock, 376 for aero item 9; then the numbered
// types, grayed when not available).
void ShowTypeRows(Guest& g, TuningScreen* screen, UiMovie* movie) {
  const int32_t category = screen->category;
  const uint32_t item = screen->item;
  if (category == 0 && item == 2) {
    MovieNode* row = FindNode(movie, 29, 5);
    row->visible = 1;
    SetNodeText(g, movie, row, 377);
    for (int32_t type = 1; type < int32_t(screen->type_count); type++) {
      row = FindNode(movie, 29, type + 5);
      row->visible = 1;
      SetRowText(g, movie, row, 380, type);
    }
  } else if (category == 4 && item == 3) {
    ShowLabelRow(g, movie, 28, 5, 377);
    if (screen->has_sixth_type != 0) {
      ShowLabelRow(g, movie, 28, 6, 376);
      for (int32_t type = 1; type + 1 < int32_t(screen->type_count); type++) {
        MovieNode* row = ChildNode(FindNode(movie, 28, 1), uint32_t(type + 6));
        row->visible = 1;
        if (tuning_addons::PartOfChoice(screen, uint32_t(type + 1))) {
          SetAddonRowText(g, screen, movie, row, uint32_t(type + 1));
          continue;
        }
        SetRowText(g, movie, row, 380, type);
      }
    } else {
      for (int32_t type = 1; type < int32_t(screen->type_count); type++) {
        MovieNode* row = ChildNode(FindNode(movie, 28, 1), uint32_t(type + 5));
        row->visible = 1;
        if (tuning_addons::PartOfChoice(screen, uint32_t(type))) {
          SetAddonRowText(g, screen, movie, row, uint32_t(type));
          continue;
        }
        SetRowText(g, movie, row, 380, type);
      }
    }
  } else if ((category == 4 && item <= 9) || (category != 4 && TypesInScene28(screen))) {
    ShowLabelRow(g, movie, 28, 5, screen->category == 4 && screen->item == 9 ? 376 : 377);
    for (int32_t type = 1; type < int32_t(screen->type_count); type++) {
      MovieNode* row =
          ShowChoiceRow(g, screen, movie, 28, uint32_t(type + 5), uint32_t(type));
      if (tuning_addons::PartOfChoice(screen, uint32_t(type))) {
        SetAddonRowText(g, screen, movie, row, uint32_t(type));
        continue;
      }
      SetRowText(g, movie, row, 380, type);
    }
  }
}

// The type page's picture (node 17): aero's by AeroPartPicture (item 3's row less one with
// the sixth type: none for its first two types); interior item 0's fixed (4 for types 1
// and 2, else 24); hidden for type 0.
void ShowTypePicture(Guest& g, TuningScreen* screen, UiMovie* movie) {
  const uint32_t type = screen->type;
  if (screen->category == 4) {
    const bool sixth = screen->item == 3 && screen->has_sixth_type != 0;
    if (sixth ? type <= 1 : type == 0) {
      SetNodeVisible(movie, -1, 17, 0);
    } else {
      ShowAeroPicture(g, screen, movie, int32_t(type) - (sixth ? 2 : 1));
    }
  } else if (screen->category == 6 && screen->item == 0) {
    if (type == 0) {
      SetNodeVisible(movie, -1, 17, 0);
      return;
    }
    SetNodeVisible(movie, -1, 17, 1);
    auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(FindNode(movie, -1, 17), 0));
    picture->texture_entry = screen->type <= 2 ? 4 : 24;
  }
}

// The type page (state 6): on the first run the header's pictures (the category's; the
// item's); the type list's rows cleared and drawn (ShowTypeRows) with their owned marks
// (scene 28's lists); the scroll arrows past eight types; exterior item 3's bar (node 2
// shown, 8 and 9's textures); node 20 for power item 2; the picture (ShowTypePicture and
// interior item 0's ShowInteriorPicture); the help by category and item (aero item 3's
// by its body kit, the sixth type's types remapped).
void RefreshTypePage(Guest& g, TuningScreen* screen, UiMovie* movie,
                     const guest::StackFrame& frame) {
  if (screen->unknown_9716 != 0) {
    SetNodeTexture(g, movie, 3, 1, uint32_t(screen->category + 1));
    if (const auto picture = ItemHeaderPicture(screen)) {
      SetNodeTexture(g, movie, 3, 2, *picture);
    }
  }
  for (int32_t child = 5; child < 15; child++) {
    MovieNode* row;
    if (screen->category == 0 && screen->item == 2) {
      row = FindNode(movie, 29, child);
    } else if (TypesInScene28(screen)) {
      row = ChildNode(FindNode(movie, 28, 1), uint32_t(child));
    } else {
      continue;
    }
    row->visible = 0;
    SetRowColor(g, movie, row, 0);
  }
  if (tuning_addons::ScrollsTypes(screen)) {
    // Aero types past ten rows (addon parts): the window's eight.
    ShowScrolledTypeRows(g, screen, movie);
    HideChoiceMarks(movie, 28);
    ShowScrolledTypeMarks(screen, movie);
  } else {
    ShowTypeRows(g, screen, movie);
    if (TypesInScene28(screen)) {
      HideChoiceMarks(movie, 28);
      ShowChoiceMarks(screen, movie, 28, screen->type_count);
    }
  }
  const int32_t count = screen->type_count;
  if (count > 8) {
    ShowScrollArrows(movie, int32_t(screen->type - screen->type_list_row), count - 1);
  } else {
    HideScrollArrows(movie);
  }
  if (screen->category == 5 && screen->item == 3) {
    SetNodeVisible(movie, 8, 2, 1);
    SetNodeTexture(g, movie, 8, 8, 3);
    SetNodeTexture(g, movie, 8, 9, 10);
  }
  SetNodeVisible(movie, -1, 20, screen->category == 0 && screen->item == 2 ? 1 : 0);
  ShowTypePicture(g, screen, movie);
  if (screen->category == 6 && screen->item == 0) {
    ShowInteriorPicture(g, screen, screen->type != 0, 0);
  }
  const uint32_t item = screen->item;
  switch (screen->category) {
    case 0:
      SetPageHelp(g, movie, 10, item == 2 ? std::optional(729u) : std::nullopt);
      break;
    case 4:
      UiMovieRestartTextScroll(g, movie, 10, 0);  // UiMovie::RestartScroll
      if (item == 3) {
        // With the sixth type, type 1 has no body kit (-1) and types 2 to 5 are 1 to 4.
        int32_t type = screen->type;
        if (screen->has_sixth_type != 0) {
          type = type >= 2 && type <= 5 ? type - 1 : type == 1 ? -1 : 0;
        }
        SetText(g, movie, 10, 0, BodyKitTypeHelp(g, screen, frame, type));
      }
      UiMovieScrollText(g, movie, 10, 0, 1u);
      break;
    case 5:
      SetPageHelp(g, movie, 10, item == 2   ? std::optional(793u)
                                : item == 3 ? std::optional(794u)
                                            : std::nullopt);
      break;
    case 6:
      SetPageHelp(g, movie, 10, item == 0   ? std::optional(847u)
                                : item == 1 ? std::optional(849u)
                                : item == 2 ? std::optional(850u)
                                            : std::nullopt);
      break;
  }
}

// A color bar's swatch (the row's child 2) colored.
void TintSwatch(MovieNode* row, const int32_t (&rgb)[3]) {
  MovieNode* tint = ChildNode(row, 2);
  tint->red = rgb[0];
  tint->green = rgb[1];
  tint->blue = rgb[2];
}

// Power train item 3's row colors (scene 32's node 2, rows 2 to 5).
constexpr int32_t kTrainSwatches[4][3] = {{0, 0, 0}, {240, 30, 30}, {30, 30, 240}, {255, 220, 30}};

// Interior item 0's colors by type (scene 32's node 3, rows from 1); types 1 and 2 share.
struct InteriorSwatches {
  int32_t count;
  int32_t rgb[4][3];
};
constexpr InteriorSwatches kInteriorSwatches[3] = {
    {4, {{170, 170, 170}, {0, 0, 0}, {240, 30, 30}, {30, 30, 240}}},
    {3, {{0, 0, 0}, {240, 30, 30}, {30, 30, 240}}},
    {4, {{0, 0, 0}, {216, 0, 150}, {42, 0, 255}, {170, 170, 170}}},
};

// The row page (state 7): aero item 4's list (scene 30: stock, 381) with its owned marks;
// power train item 3's row (scene 32, 377) and its colors; interior item 0's colors by
// type; aero item 4's picture, interior item 0's node 17 (hidden for type 0) and
// ShowInteriorPicture (the bonnet's choice); the help (759 for power train item 3, 848
// for interior item 0).
void RefreshRowPage(Guest& g, TuningScreen* screen, UiMovie* movie) {
  for (uint32_t child = 5; child < 15; child++) {
    if (screen->category == 4 && screen->item == 4) {
      ChildNode(FindNode(movie, 30, 1), child)->visible = 0;
    }
  }
  if (screen->category == 4 && screen->item == 4) {
    ShowLabelRow(g, movie, 30, 5, 377);
    ShowLabelRow(g, movie, 30, 6, 381);
  } else if (screen->category == 1 && screen->item == 3) {
    MovieNode* row = ChildNode(FindNode(movie, 32, 2), 1);
    row->visible = 1;
    SetNodeText(g, movie, row, 377);
  }
  if (screen->category == 4 && screen->item == 4) {
    HideChoiceMarks(movie, 30);
    ShowChoiceMarks(screen, movie, 30, screen->row_count);
  }
  if (screen->category == 1 && screen->item == 3) {
    MovieNode* bar = FindNode(movie, 32, 2);
    for (uint32_t k = 0; k < 4; k++) {
      TintSwatch(ChildNode(bar, k + 2), kTrainSwatches[k]);
    }
  } else if (screen->category == 6 && screen->item == 0) {
    for (uint32_t child = 1; child < 7; child++) {
      ChildNode(FindNode(movie, 32, 3), child)->visible = 0;
    }
    const uint32_t type = screen->type;
    if (type >= 1 && type <= 4) {
      const InteriorSwatches& swatches = kInteriorSwatches[type <= 2 ? 0 : type - 2];
      MovieNode* bar = FindNode(movie, 32, 3);
      for (int32_t k = 0; k < swatches.count; k++) {
        MovieNode* row = ChildNode(bar, uint32_t(k + 1));
        row->visible = 1;
        TintSwatch(row, swatches.rgb[k]);
      }
    }
  }
  if (screen->category == 4) {
    if (screen->item == 4) {
      ShowBonnetPicture(g, screen, movie);
    }
  } else if (screen->category == 6 && screen->item == 0) {
    SetNodeVisible(movie, -1, 17, screen->type != 0 ? 1 : 0);
  }
  if (screen->category == 6 && screen->item == 0) {
    ShowInteriorPicture(g, screen, screen->type != 0, screen->bonnet_choice);
  }
  std::optional<uint32_t> help;
  if (screen->category == 1) {
    if (screen->item == 3) {
      help = 759;
    }
  } else if (screen->category == 6 && screen->item == 0) {
    help = 848;
  }
  SetPageHelp(g, movie, 10, help);
}

// The option page (state 8): on exterior item 1's first run the header's pictures (6,
// 31); the option lists' rows cleared and drawn (tires, scene 33: 200 to 202; aero item
// 4, scene 31: 382, 383; exterior item 1, scene 28: stock, 395) with their owned marks
// (tires and exterior item 1); the stand's command 4 for exterior item 1; aero item 4's
// picture; the help (782 or 791 plus the option for tires and exterior item 1).
void RefreshOptionPage(Guest& g, TuningScreen* screen, UiMovie* movie) {
  auto exterior_1 = [screen] { return screen->category == 5 && screen->item == 1; };
  auto aero_4 = [screen] { return screen->category == 4 && screen->item == 4; };
  if (exterior_1() && screen->unknown_9716 != 0) {
    SetNodeTexture(g, movie, 3, 1, 6);
    SetNodeTexture(g, movie, 3, 2, 31);
  }
  for (int32_t child = 5; child < 15; child++) {
    if (aero_4()) {
      FindNode(movie, 31, child)->visible = 0;
    } else if (screen->category == 3) {
      ChildNode(FindNode(movie, 33, 1), uint32_t(child))->visible = 0;
    } else if (exterior_1()) {
      ChildNode(FindNode(movie, 28, 1), uint32_t(child))->visible = 0;
    }
  }
  if (screen->category == 3) {
    ShowLabelRow(g, movie, 33, 5, 200);
    ShowLabelRow(g, movie, 33, 6, 201);
    ShowLabelRow(g, movie, 33, 7, 202);
  }
  if (aero_4()) {
    for (int32_t child : {5, 6}) {
      MovieNode* row = FindNode(movie, 31, child);
      row->visible = 1;
      SetNodeText(g, movie, row, child == 5 ? 382 : 383);
    }
  } else if (exterior_1()) {
    ShowLabelRow(g, movie, 28, 5, 377);
    ShowLabelRow(g, movie, 28, 6, 395);
  }
  if (screen->category == 3) {
    HideChoiceMarks(movie, 33);
    ShowChoiceMarks(screen, movie, 33, screen->option_count);
  } else if (exterior_1()) {
    HideChoiceMarks(movie, 28);
    ShowChoiceMarks(screen, movie, 28, screen->option_count);
  }
  if (exterior_1()) {
    GarageStageCommand(g, Stand(), 4u);  // GarageStage::Command
  }
  if (aero_4()) {
    ShowBonnetPicture(g, screen, movie);
  }
  std::optional<uint32_t> help;
  if (screen->category == 3) {
    help = screen->option + 782;
  } else if (exterior_1()) {
    help = screen->option + 791;
  }
  SetPageHelp(g, movie, 10, help);
}

}  // namespace

// TuningScreen::Refresh: the shop's screen redrawn for its state: what every state shows
// (ShowShopFrame), then the state's page: 3 categories, 4 items, 5 levels, 6 types, 7
// rows, 8 options, 15 to 17 the wheel pages (SetStateTexts), 18 the paint, 19 to 22 the
// light kits, 23 to 37 the vinyl editor (exterior item 6) or the sticker editor's header,
// 38 to 52 the sticker editor's header, 53 to 58 the interior. Returns false for the
// states that keep asking (10, 12 to 14 and those outside 3 to 58).
bool RefreshTuningScreen(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 368);
  UiMovie* movie = FindMovie(kTuningMovie);
  ShowShopFrame(g, screen, movie);
  const int32_t state = screen->state;
  switch (state) {
    case 3: RefreshCategoryPage(g, screen, movie); return true;
    case 4: RefreshItemPage(g, screen, movie); return true;
    case 5: RefreshLevelPage(g, screen, movie); return true;
    case 6: RefreshTypePage(g, screen, movie, frame); return true;
    case 7: RefreshRowPage(g, screen, movie); return true;
    case 8: RefreshOptionPage(g, screen, movie); return true;
    case 9:
    case 11: return true;
    case 15:
    case 16:
    case 17: SetStateTexts(g, screen); return true;
    case 18: RefreshPaint(g, screen); return true;
  }
  if (state >= 19 && state <= 22) {
    RefreshLightKits(g, screen);
  } else if (state >= 23 && state <= 37) {
    if (screen->category == 5 && screen->item == 6) {
      RefreshVinylEditor(g, screen);
    } else {
      RefreshStickerHeader(g, screen);
    }
  } else if (state >= 38 && state <= 52) {
    RefreshStickerHeader(g, screen);
  } else if (state >= 53 && state <= 58) {
    RefreshInterior(g, screen);
  } else {
    return false;
  }
  return true;
}

// TuningScreen::Command25, 26 and 27: a vinyl editor page: on its first run its animation
// restarted, or the command ended at once; the help line set.
void VinylEditorPage(Guest& g, TuningScreen* screen, int32_t animation, uint32_t help) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = FindMovie(kVinylMovie);
  if (screen->unknown_9716 != 0) {
    if (screen->unknown_9720 != 0) {
      FinishCommand(screen->pages);
      screen->unknown_9720 = 0;
    } else {
      Replay(g, movie, animation, 1);
    }
    screen->unknown_9716 = 0;
  }
  SetHelpLine(g, movie, help);
}

// The movie the state's pages are in: the vinyl editor's (states 23 to 37), the sticker
// editor's (38 to 52), for state 61 the vinyl editor's with exterior item 6 else the
// sticker editor's, else the shop's.
uint32_t StateMovie(const TuningScreen* screen) {
  const int32_t state = screen->state;
  if (state < 23) {
    return kTuningMovie;
  }
  if (state <= 37) {
    return kVinylMovie;
  }
  if (state <= 52) {
    return kStickerMovie;
  }
  if (state != 61) {
    return kTuningMovie;
  }
  return screen->category == 5 && screen->item == 6 ? kVinylMovie : kStickerMovie;
}

// The queue's command `command` (0 to 64) started.
void RunTuningCommand(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher,
                      uint32_t command) {
  switch (command) {
    case 0: PlayTuningIntro(g, screen); break;
    case 1: MoveCategory(g, screen); break;
    case 2: OpenItems(g, screen); break;
    case 3: ShowLevels(g, screen); break;
    case 4: ShowTypes(g, screen); break;
    case 5: TuningCommand5(g, screen); break;
    case 6: ShowOptions(g, screen); break;
    case 7: TuningCommand7(g, screen); break;
    case 8: TuningCommand8(g, screen); break;
    case 9: TuningCommand9(g, screen); break;
    case 10: TuningCommand10(g, screen); break;
    case 11: TuningCommand11(g, screen); break;
    case 12: TuningCommand12(g, screen); break;
    case 13: TuningCommand13(g, screen); break;
    case 14: TuningCommand14(g, screen); break;
    case 15: TuningCommand15(g, screen); break;
    case 16: TuningCommand16(g, screen); break;
    case 17: TuningCommand17(g, screen); break;
    case 18: TuningCommand18(g, screen); break;
    case 19: TuningCommand19(g, screen); break;
    case 20:
      TuningCommand20(g, screen, int32_t(screen->unknown_9644), int32_t(screen->unknown_9648));
      break;
    case 21: TuningCommand21(g, screen); break;
    case 22: TuningCommand22(g, screen); break;
    case 23: TuningCommand23(g, screen); break;
    case 25: VinylEditorPage(g, screen, 227, 821); break;
    case 26: VinylEditorPage(g, screen, 229, 822); break;
    case 27: VinylEditorPage(g, screen, 230, 823); break;
    case 29: TuningDecalCommand(g, screen); break;
    case 30: TuningCommand30(g, screen, dispatcher); break;
    case 31: TuningCommand31(g, screen); break;
    case 32: TuningCommand32(g, screen); break;
    case 33: TuningCommand33(g, screen); break;
    case 34: TuningCommand34(g, screen); break;
    case 35: TuningCommand35(g, screen); break;
    case 36: TuningCommand36(g, screen); break;
    case 37: TuningCommand37(g, screen); break;
    case 38: TuningCommand38(g, screen); break;
    case 39: TuningCommand39(g, screen); break;
    case 40: TuningCommand40(g, screen); break;
    case 41: TuningCommand41(g, screen); break;
    case 42: TuningCommand42(g, screen); break;
    case 43: TuningCommand43(g, screen); break;
    case 44: TuningCommand44(g, screen); break;
    case 45: StickerEditPage(g, screen, 212, 842); break;
    case 47: StickerEditPage(g, screen, 214, 843); break;
    case 49: StickerEditPage(g, screen, 215, 844); break;
    case 46:
    case 48:
    case 50: TuningCommand46(g, screen); break;
    case 51: TuningCommand51(g, screen); break;
    case 52: TuningCommand52(g, screen, dispatcher); break;
    case 53: FinishCommand(screen->pages); break;
    case 54: TuningCommand54(g, screen); break;
    case 55: TuningCommand55(g, screen); break;
    case 56: TuningCommand56(g, screen); break;
    case 57: TuningCommand57(g, screen); break;
    case 58: TuningCommand58(g, screen); break;
    case 63: ShowDialog(g, screen, dispatcher); break;
    case 64: MarkPick(g, screen); break;
    default: break;  // 24 and 28 only print (a print that does nothing); 59 to 62 nothing.
  }
}

// TuningScreen::Update: each tick of the shop: the screen refreshed while asked (until
// the refresh answers nonzero), the queue's command started once, the state's movie run
// and the queue stepped when it ends (or at once for a command past 64), then the lists,
// power graph, stand and, when asked, the car stored and the stand restored. The title
// print and the state's debug overlay step only print through a print that does nothing.
void UpdateTuningScreen(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 144);
  if (screen->refresh == 1) {
    screen->refresh = RefreshTuningScreen(g, screen) ? 0 : 1;
  }
  ScreenPages* pages = screen->pages;
  const int32_t command = pages->pending;
  UiMovie* movie = FindMovie(StateMovie(screen));
  UpdateBusyIcon(g, screen);
  auto run_movie = [&] { return UiMovieRun(g, movie, 0u) == 0; };
  if (command == -1) {
    run_movie();
  } else if (uint32_t(command) > 64) {
    run_movie();
    FinishCommand(screen->pages);
  } else {
    if (pages->unknown_24 == 0) {
      pages->unknown_24 = 1;
      RunTuningCommand(g, screen, dispatcher, uint32_t(command));
    }
    const bool ended = run_movie();
    if (ended && command == 32) {
      TuningCommand32Done(g, screen);
    }
    if (ended) {
      FinishCommand(screen->pages);
    }
  }
  UpdateItems(g, screen);
  TuningScreenDrawPowerGraph(g, screen);
  RefreshMenu(g, screen);
  UpdateListDots(g, screen);
  UpdateListCounter(g, screen);
  UpdateStand(g, screen);
  if (screen->unknown_9732 != 0) {
    StoreToGarageCar(g, screen);
    SetCarStats(g, screen);
    RestoreStand(g, screen);
    screen->unknown_9732 = 0;
  }
}

}  // namespace game

#define SBX_TUNING_COMMANDS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                   \
  guest::Guest g(ctx, base);

#define SBX_TUNING_SCREEN_ARG guest::At<game::TuningScreen>(ctx.r3.u32)

extern "C" GUEST_FUNC(sub_821F8CD8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F8CD8)
  game::TuningCommand35(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F57B8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F57B8)
  game::TuningCommand32Done(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F72E0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F72E0)
  game::TuningCommand46(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821ECA20) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821ECA20)
  game::HidePartMarks(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821ED050) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821ED050)
  game::UpdateListCounter(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F0388) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F0388)
  game::SetPartName(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_82200C90) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82200C90)
  game::TuningCommand31(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821DDDD0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DDDD0)
  game::RefitAxles(g, SBX_TUNING_SCREEN_ARG);
}

// r4 shown, r5 the picture.
extern "C" GUEST_FUNC(sub_821D8838) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D8838)
  game::ShowInteriorPicture(g, SBX_TUNING_SCREEN_ARG, ctx.r4.s32 != 0, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_821E7558) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E7558)
  game::TuningCommand9(g, SBX_TUNING_SCREEN_ARG);
}

// r3 not read.
extern "C" GUEST_FUNC(sub_821DDF20) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DDF20)
  game::HideTireMarks(g);
}

// r4 and r5 the two animations' pages.
extern "C" GUEST_FUNC(sub_822003B0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822003B0)
  game::TuningCommand20(g, SBX_TUNING_SCREEN_ARG, ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_821F5DB8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F5DB8)
  game::RefreshStickerHeader(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821CAE68) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CAE68)
  game::PreviewLightKit(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D4608) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D4608)
  game::UpdateBusyIcon(g, SBX_TUNING_SCREEN_ARG);
}

// r4 the row's node, r5 the group, r6 the index.
extern "C" GUEST_FUNC(sub_821ECAB0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821ECAB0)
  game::ShowPartMarks(SBX_TUNING_SCREEN_ARG, guest::At<game::MovieNode>(ctx.r4.u32), ctx.r5.u32,
                      ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_821F5CA8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F5CA8)
  game::StickerDialogNo(g, SBX_TUNING_SCREEN_ARG);
}

// r3 the stand's holder, r4 and r5 the two levels.
extern "C" GUEST_FUNC(sub_8217B9A8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_8217B9A8)
  game::FitSelectedCar(g, guest::At<game::GarageStageHolder>(ctx.r3.u32), uint8_t(ctx.r4.u32),
                       uint8_t(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_821E9DF0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E9DF0)
  game::TuningCommand54(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821CEBE8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CEBE8)
  game::PlayTuningIntro(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FB538) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FB538)
  game::TuningCommand44(g, SBX_TUNING_SCREEN_ARG);
}

// r4 the mode's dispatcher.
extern "C" GUEST_FUNC(sub_821F5B10) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F5B10)
  game::TuningCommand52(g, SBX_TUNING_SCREEN_ARG, guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

// r4 the mode's dispatcher.
extern "C" GUEST_FUNC(sub_82200B60) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82200B60)
  game::TuningCommand30(g, SBX_TUNING_SCREEN_ARG, guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

// r4 which part (0 all).
extern "C" GUEST_FUNC(sub_821CAFE0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CAFE0)
  game::PreviewParts(g, SBX_TUNING_SCREEN_ARG, ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_821DDFE8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DDFE8)
  game::HideNode19(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821EBEC0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821EBEC0)
  game::TuningCommand58(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FE240) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FE240)
  game::TuningCommand17(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E81A8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E81A8)
  game::TuningCommand12(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821EAA38) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821EAA38)
  game::TuningCommand56(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F6F50) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F6F50)
  game::TuningCommand37(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F93D0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F93D0)
  game::TuningCommand39(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_82200068) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82200068)
  game::TuningCommand19(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FE740) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FE740)
  game::TuningCommand18(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821ECBD0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821ECBD0)
  game::PlayGroupAnimation(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F4290) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F4290)
  game::TuningCommand8(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E7070) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E7070)
  game::TuningCommand7(g, SBX_TUNING_SCREEN_ARG);
}

// TuningScreen::Command45, 47 and 49.
extern "C" GUEST_FUNC(sub_821F9508) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F9508)
  game::StickerEditPage(g, SBX_TUNING_SCREEN_ARG, 212, 842);
}

extern "C" GUEST_FUNC(sub_821F96B8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F96B8)
  game::StickerEditPage(g, SBX_TUNING_SCREEN_ARG, 214, 843);
}

extern "C" GUEST_FUNC(sub_821F9868) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F9868)
  game::StickerEditPage(g, SBX_TUNING_SCREEN_ARG, 215, 844);
}

extern "C" GUEST_FUNC(sub_821F9A18) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F9A18)
  game::TuningCommand51(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FFDE0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FFDE0)
  game::TuningDecalCommand(g, SBX_TUNING_SCREEN_ARG);
}

// r4 all, r5 the row.
extern "C" GUEST_FUNC(sub_822014E8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822014E8)
  game::HighlightLayerRows(g, SBX_TUNING_SCREEN_ARG, ctx.r4.u32 != 0, ctx.r5.s32);
}

// r4 all.
extern "C" GUEST_FUNC(sub_82201658) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82201658)
  game::HighlightSelectedLayer(g, SBX_TUNING_SCREEN_ARG, ctx.r4.u32 != 0);
}

extern "C" GUEST_FUNC(sub_82200778) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82200778)
  game::TuningCommand23(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821DF200) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DF200)
  game::PreviewWheels(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F5938) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F5938)
  game::TuningCommand42(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821EA2D0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821EA2D0)
  game::TuningCommand55(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FD310) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FD310)
  game::TuningCommand15(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FABC0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FABC0)
  game::TuningCommand33(g, SBX_TUNING_SCREEN_ARG);
}

// r4 show.
extern "C" GUEST_FUNC(sub_82201018) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82201018)
  game::ShowOptionMarks(g, SBX_TUNING_SCREEN_ARG, ctx.r4.u32 != 0);
}

// r4 the mode's dispatcher.
extern "C" GUEST_FUNC(sub_821D4738) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D4738)
  game::ShowDialog(g, SBX_TUNING_SCREEN_ARG, guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821E7C38) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E7C38)
  game::TuningCommand11(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E6208) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E6208)
  game::PreviewInteriorChoices(g, SBX_TUNING_SCREEN_ARG);
}

// r4 show.
extern "C" GUEST_FUNC(sub_82201BE8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_82201BE8)
  game::ShowItems(g, SBX_TUNING_SCREEN_ARG, ctx.r4.u32 != 0);
}

extern "C" GUEST_FUNC(sub_821FB010) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FB010)
  game::TuningCommand41(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F0430) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F0430)
  game::RefreshPaint(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821CEF80) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CEF80)
  game::OpenItems(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821CED10) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CED10)
  game::MoveCategory(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FAD88) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FAD88)
  game::TuningCommand40(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F0100) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F0100)
  game::SetStateTexts(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FA8F8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FA8F8)
  game::TuningCommand32(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822004A0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822004A0)
  game::TuningCommand22(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FB268) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FB268)
  game::TuningCommand43(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E06E8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E06E8)
  game::ShowTireMarks(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F8D40) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F8D40)
  game::TuningCommand36(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E94A8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E94A8)
  game::TuningCommand14(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822011F8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822011F8)
  game::LayOutItems(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822023C0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822023C0)
  game::ApplyDecals(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821ECD00) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821ECD00)
  game::UpdateListDots(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822017D0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822017D0)
  game::UpdateItems(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F8970) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F8970)
  game::TuningCommand34(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F9018) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F9018)
  game::TuningCommand38(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D2690) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D2690)
  game::TuningCommand5(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F5EB0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F5EB0)
  game::ApplyAreaDecals(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D8350) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D8350)
  game::UpdateStand(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FD830) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FD830)
  game::TuningCommand16(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821E8968) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E8968)
  game::TuningCommand13(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821EAFB8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821EAFB8)
  game::TuningCommand57(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D7DE0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D7DE0)
  game::PickCameraPreset(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822065C8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822065C8)
  game::TuningCommand21(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F18E0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F18E0)
  game::TuningCommand10(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D4928) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D4928)
  game::MarkPick(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D3538) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D3538)
  game::ShowOptions(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821DEBB0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DEBB0)
  game::PreviewItem(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F2F18) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F2F18)
  game::FillPartRows(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821CF7F8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821CF7F8)
  game::ShowLevels(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F0698) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F0698)
  game::RefreshLightKits(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821F0DF8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821F0DF8)
  game::RefreshInterior(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_822054E8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_822054E8)
  game::RefreshVinylEditor(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821D0FA8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D0FA8)
  game::ShowTypes(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821DF3B0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DF3B0)
  game::RestoreStand(g, SBX_TUNING_SCREEN_ARG);
}

// TuningScreen::AeroPartValue: r3 the screen, r4 the row, r5 the aero item.
extern "C" GUEST_FUNC(sub_821DC718) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821DC718)
  const int32_t picture = game::AeroPartPicture(g, SBX_TUNING_SCREEN_ARG, ctx.r4.s32, ctx.r5.s32);
  ctx.r3.u64 = uint32_t(picture);
}

extern "C" GUEST_FUNC(sub_821D6DB8) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821D6DB8)
  game::RefreshMenu(g, SBX_TUNING_SCREEN_ARG);
}

extern "C" GUEST_FUNC(sub_821FEF00) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FEF00)
  game::VinylEditorPage(g, SBX_TUNING_SCREEN_ARG, 227, 821);
}

extern "C" GUEST_FUNC(sub_821FF518) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FF518)
  game::VinylEditorPage(g, SBX_TUNING_SCREEN_ARG, 229, 822);
}

extern "C" GUEST_FUNC(sub_821FF940) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821FF940)
  game::VinylEditorPage(g, SBX_TUNING_SCREEN_ARG, 230, 823);
}

// TuningScreen::Update: r3 the screen, r4 the mode's dispatcher.
// Returns 1 when drawn, 0 for the states that keep asking.
extern "C" GUEST_FUNC(sub_821E1ED0) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E1ED0)
  ctx.r3.u64 = game::RefreshTuningScreen(g, SBX_TUNING_SCREEN_ARG) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821E5010) {
  SBX_TUNING_COMMANDS_FALLBACK(sub_821E5010)
  game::UpdateTuningScreen(g, SBX_TUNING_SCREEN_ARG, guest::At<game::MessageDispatcher>(ctx.r4.u32));
}
