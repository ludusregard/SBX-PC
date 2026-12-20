// The tuning shop's menu pages: entering and leaving the
// editors, leaving the shop, and the small page steps the menu's input shares.

#include <cmath>
#include <iterator>

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/car_registry.h"
#include "game/car_makers.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/scene_models.h"
#include "game/table_refs.h"
#include "game/tuning_addons.h"
#include "game/tuning_data.h"
#include "game/tuning_pages.h"
#include "game/material_passes.h"
#include "game/tuning_screen.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "hooks/cut_car_wheels.h"
#include "renderer/buffers.h"


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using base::TruncateToInt32;


// The fades' passes (read-only words).
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;

constexpr int32_t kCategoryExterior = 5;
constexpr uint8_t kItemVinyl = 6;
constexpr uint8_t kItemStickers = 7;

// The screen's states (TuningScreen::state) these steps go to, and the
// commands that run their movie steps.
enum State : int32_t {
  kCategoryMenu = 4,
  kVinylMenu = 23,
  kStickerAreas = 38,
  kShopExterior = 61,
  kEditorClosed = 62,
};
enum Command : int32_t {
  kOpenItems = 2,
  kOpenVinylMenu = 15,
  kOpenStickerAreas = 32,
};

// The shop's message to its mode: leave the screen.
constexpr uint32_t kLeaveMessage = 11;

void PushHistory(TuningScreen* screen, int32_t state) {
  *Element<i32_be>(AddressOf(screen->history), screen->history_depth) = state;
  screen->history_depth = uint8_t(screen->history_depth + 1);
}

enum Action : uint32_t {
  kUp = 153,
  kDown = 154,
  kLeft = 155,
  kRight = 156,
  kBack = 158,
  kAccept = 159,
  kUpAlt = 167,
  kDownAlt = 168,
  kLeftAlt = 169,
  kRightAlt = 170,
};

// Menu sounds (MenuSound::Play).
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundMove = 4;

bool Fired(Guest& g, ActionMapperEntry* entry, uint32_t action, uint32_t alternative) {
  return MapperReads(g, entry, ActionMapperSlots::kFired, action) ||
         MapperReads(g, entry, ActionMapperSlots::kFired, alternative);
}

bool Pressed(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return MapperReads(g, entry, ActionMapperSlots::kPressed, action);
}

// The page `from` goes on to `state` (`from` kept in the history) and queues
// `command`.
void GoForward(TuningScreen* screen, int32_t from, int32_t state, int32_t command) {
  PushHistory(screen, from);
  screen->state = state;
  ResetCommandQueue(screen->pages, state);
  QueueCommands(screen->pages, command, -1, state);
}

// The page goes back to the state before it and queues `command`.
void GoBack(TuningScreen* screen, int32_t command) {
  screen->history_depth = uint8_t(screen->history_depth - 1);
  screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
  ResetCommandQueue(screen->pages, screen->state);
  QueueCommands(screen->pages, command, -1, screen->state);
}

UiMovie* TuningMovie() {
  return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kTuningMovie)));
}

void Show(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}

void Hide(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}

// A node by its address, 0 included: the originals read and write a missing
// node's words at their offsets from address 0.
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

// A bar's primitive (child 8 of the node): its right edge's four vertices
// (2 to 5) placed for `value`, out of 360.
void PlaceBar(MovieNode* node, int32_t value) {
  const float kInnerWidth = *At<f32_be>(0x82002C10);  // 240
  const float kOuterWidth = *At<f32_be>(0x8200B4EC);  // 480
  const float kPerStep = *At<f32_be>(0x820021BC);     // 1/360
  auto* bar = reinterpret_cast<MoviePrimitive*>(ChildNode(node, 8));
  MovieVertex* vertices[4];
  for (uint32_t k = 0; k < 4; k++) {
    vertices[k] = bar->VertexAt(2 + k);
  }
  vertices[0]->x = float(value) * kInnerWidth * kPerStep;
  vertices[1]->x = float(value) * kInnerWidth * kPerStep;
  vertices[2]->x = float(value) * kOuterWidth * kPerStep;
  vertices[3]->x = float(value) * kOuterWidth * kPerStep;
}

// A gradient's primitive (child 4 of scene 21's node): vertices 0 and 2 one
// color, 1 and 3 the color made from `hsv` (worked out on the caller's frame).
void SetGradient(UiMovie* movie, int32_t node, int32_t from, uint32_t hsv, uint32_t rgb) {
  const float kColorScale = *At<f32_be>(0x82000C54);  // 255
  HsvToRgb(At<f32_be>(rgb), At<f32_be>(hsv));
  auto* gradient = reinterpret_cast<MoviePrimitive*>(ChildNode(FindNode(movie, 21, node), 4));
  MovieVertex* vertices[4];
  for (uint32_t k = 0; k < 4; k++) {
    vertices[k] = gradient->VertexAt(k);
  }
  const f32_be* color = At<f32_be>(rgb);
  const int32_t red = TruncateToInt32(double(float(color[0]) * kColorScale));
  const int32_t green = TruncateToInt32(double(float(color[1]) * kColorScale));
  const int32_t blue = TruncateToInt32(double(float(color[2]) * kColorScale));
  for (uint32_t k : {0u, 2u}) {
    vertices[k]->red = from;
    vertices[k]->green = from;
    vertices[k]->blue = from;
  }
  for (uint32_t k : {1u, 3u}) {
    vertices[k]->red = red;
    vertices[k]->green = green;
    vertices[k]->blue = blue;
  }
}

}  // namespace

// WheelShop::MaxInchUp (sub_821ED5D8): how many inches the wheel shop's
// inch page offers for the garage's car shown (by car id; 0 past the table).
// The table is SBX's CarInchUps (game/tuning_data.h; an addon car's row its
// base car's unless it gives its own).
uint32_t WheelShopMaxInchUp(const TuningScreen* screen) {
  const SavedCar& saved = screen->save->garage.Selected();
  const int32_t car_id = int32_t(uint32_t(reinterpret_cast<const Car*>(saved.car)->car_id));
  return uint32_t(tuning_data::MaxInchUp(car_id));
}

// TuningScreen::ShowPricePanel (sub_821D82A8): the price panel (node 19) shown,
// then hidden again on the pages that have none.
void ShowPricePanel(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  Show(g, movie, -1, 19);
  const int32_t state = screen->state;
  const bool hide = state == 16 ? screen->wheel_brand == 0
                                : state == 9 || state == 10 || state == 11 || state == 14;
  if (hide) {
    Hide(g, movie, -1, 19);
  }
}

// TuningScreen::Leave (sub_821E09B0): the money and the choices stored, then
// the mode told to leave the screen.
void LeaveTuningScreen(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  screen->save->unknown_6116 = uint32_t(int32_t(screen->money));  // The save's money
  StoreToGarageCar(g, screen);
  StoreOwnedParts(screen);
  QueueMessage(dispatcher, kLeaveMessage);
}

// TuningScreen::BackToItems (sub_821D6C00): an editor's images unloaded and the
// menu back to the category's item list.
void BackToItems(Guest& g, TuningScreen* screen) {
  if (!FadesDone()) {
    return;
  }
  DecalImagesUnloadAll(g, &screen->decal_images);
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  screen->unknown_9720 = 1;
  int32_t state;
  do {
    screen->history_depth = uint8_t(screen->history_depth - 1);
    state = *Element<i32_be>(AddressOf(screen->history), screen->history_depth);
    screen->state = state;
  } while (state != kCategoryMenu);
  ResetCommandQueue(screen->pages, state);
  QueueCommands(screen->pages, kOpenItems, -1, screen->state);
}

// TuningScreen::LeaveEditor (sub_821D6AB0): an editor closed back to the
// exterior's item list, the screen faded in.
void LeaveEditor(Guest& g, TuningScreen* screen) {
  if (!FadesDone()) {
    return;
  }
  PushHistory(screen, kShopExterior);
  screen->state = kEditorClosed;
  screen->refresh = 1;
  ResetCommandQueue(screen->pages, kEditorClosed);
  ShowPage(screen->pages, screen->state);
  ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
  UiMovie* movie = TuningMovie();
  const int32_t animation = screen->item + 2;
  UiMovieFinish(g, movie, 27, animation);
  UiMoviePlay(g, movie, 27, animation, 1u, 0u, 0u, 0u);
  UiMovieLoop(movie, 27, animation);
  static constexpr uint32_t kBusyIcon[5] = {0, kTuningMovie, 172, 171, 173};
  for (int i = 0; i < 5; i++) {
    screen->busy_icon[i] = kBusyIcon[i];
  }
}

// TuningScreen::EnterEditor (sub_821D6938): once the images are loaded, the
// screen fades in on the vinyl editor's menu or the sticker editor's areas.
void EnterEditor(Guest& g, TuningScreen* screen) {
  if (!FadesDone() || !DecalImagesAllLoaded(&screen->decal_images)) {
    return;
  }
  ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
  if (screen->category != kCategoryExterior ||
      (screen->item != kItemVinyl && screen->item != kItemStickers)) {
    return;
  }
  BindVinylTextures(screen);
  KeepListTextures(screen);
  PushHistory(screen, kCategoryMenu);
  ResetCommandQueue(screen->pages, screen->state);
  if (screen->category == kCategoryExterior && screen->item == kItemVinyl) {
    screen->state = kVinylMenu;
    QueueCommands(screen->pages, kOpenVinylMenu, -1, kVinylMenu);
    SetUpVinylBusyIcon(screen);
  } else {
    screen->state = kStickerAreas;
    QueueCommands(screen->pages, kOpenStickerAreas, -1, kStickerAreas);
  }
}

// TuningScreen::SetAeroAvailability (sub_821DC5A0): which aero items the car's
// body kit leaves to buy (every one without a kit).
void SetAeroAvailability(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t parts = frame.Local(128), copy = frame.Local(80);
  const uint32_t car_id = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id;
  const uint32_t found = guest::AddressOf(GetCarPartsInto(At<u32_be>(parts), car_id));  // Params::GetCarParts
  renderer::Memcpy(g, copy, found, 36u);                      // memcpy
  const int32_t kit = screen->parts.aero_9_current;
  if (kit == 0) {
    for (u32_be& available : screen->aero_available) {
      available = 1;
    }
    return;
  }
  const uint32_t record = guest::AddressOf(GetAeroPartOf(g, 82, At<AeroPart36>(parts), At<u32_be>(copy), kit));  // AeroParts::Get82
  const uint32_t flags = At<AeroPart>(record)->unknown_24;
  // The kit replaces items 0 to 2 and 8; flag 0x1 leaves item 4 to buy, 0x2 item 3.
  static constexpr uint32_t kWithKit[10] = {0, 0, 0, 0, 0, 1, 1, 1, 0, 1};
  for (int k = 0; k < 10; k++) {
    if (k != 3) {
      screen->aero_available[k] = kWithKit[k];
    }
  }
  screen->aero_available[4] = (flags & 1) != 0 ? 1 : 0;
  screen->aero_available[3] = (flags & 2) != 0 ? 1 : 0;
}

// TuningScreen::TestAndSetWheelFlag (sub_821CC4D0): the wheel's owned flag
// (wheels are numbered through the groups) set; its value before, 0 for a
// number past the groups.
// The groups are SBX's WheelBrands table's (game/tuning_data.h).
int32_t TestAndSetWheelFlag(TuningScreen* screen, int32_t wheel) {
  uint32_t group = 0;
  int32_t index = 0;
  if (!tuning_data::BrandOfNumber(wheel, group, index)) {
    return 0;
  }
  i32_be& owned = tuning_addons::OwnedEntry(screen, group, uint32_t(index));
  const int32_t before = owned;
  owned = 1;
  return before;
}

// Color::HsvToRgb (sub_821E6F28): hue (0 to 360), saturation and value to red,
// green, blue and an alpha of 1. A gray (no saturation) sets the three colors
// only, a hue that comes out negative nothing.
void HsvToRgb(f32_be* rgb, const f32_be* hsv) {
  const float zero = *At<f32_be>(0x82000A24);
  const float one = *At<f32_be>(0x82000A20);
  const float sixtieth = *At<f32_be>(0x820029C0);
  const float saturation = hsv[1];
  if (saturation == zero) {
    rgb[0] = float(hsv[2]);
    rgb[1] = float(hsv[2]);
    rgb[2] = float(hsv[2]);
    return;
  }
  const float value = hsv[2];
  const float scaled = float(hsv[0]) * sixtieth;
  const int32_t whole = TruncateToInt32(double(scaled));
  const int32_t sector = whole % 6;
  const float fraction = scaled - float(sector);
  const float p = (one - saturation) * value;
  const float q = float(-std::fma(double(saturation), double(fraction), -double(one))) * value;
  const float t =
      float(-std::fma(double(one - fraction), double(saturation), -double(one))) * value;
  float red, green, blue;
  switch (uint32_t(sector)) {
    case 0: red = value; green = t; blue = p; break;
    case 1: red = q; green = value; blue = p; break;
    case 2: red = p; green = value; blue = t; break;
    case 3: red = p; green = q; blue = value; break;
    case 4: red = t; green = p; blue = value; break;
    case 5: red = value; green = p; blue = q; break;
    default: return;
  }
  rgb[0] = red;
  rgb[1] = green;
  rgb[2] = blue;
  rgb[3] = one;
}

// TuningScreen::SetBrandLogo (sub_821ED0E8): the brand page's logo (node 17's
// first child) shows the wheel brand's texture entry; brand 0 (and past 16)
// leaves it.
// The logos are SBX's WheelBrands table's (game/tuning_data.h). An addon
// brand shows its Logo brand's, or none (hidden; shown again on a brand with one).
void SetBrandLogo(TuningScreen* screen) {
  static bool hidden = false;
  auto* logo = reinterpret_cast<MoviePicture*>(ChildNode(FindNode(TuningMovie(), -1, 17), 0));
  const uint32_t brand = uint32_t(int32_t(screen->wheel_brand));
  if (brand == 0 || brand >= tuning_addons::BrandCount()) {
    return;
  }
  const int32_t entry = tuning_addons::BrandLogo(brand);
  if (entry >= 0) {
    logo->texture_entry = uint32_t(entry);
  }
  if (entry < 0 || hidden) {
    hidden = entry < 0;
    logo->node.visible = hidden ? 0 : 1;
  }
}

// TuningScreen::SetLightKind0Bars (sub_821E8638): the light kit's kind 0 page's
// three bars (scene 23's nodes 2 to 4) for its three values.
void SetLightKind0Bars(TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  for (int32_t k = 0; k < 3; k++) {
    PlaceBar(FindNode(movie, 23, 2 + k), screen->light_kit_a[k]);
  }
}

// TuningScreen::SetLightKind1Bar (sub_821E9370): kind 1's bar (scene 24's node 3).
void SetLightKind1Bar(TuningScreen* screen) {
  PlaceBar(FindNode(TuningMovie(), 24, 3), screen->light_kit_b[1]);
}

// TuningScreen::SetPaintGradients (sub_821E7990): the paint page's value bar
// (white to the hue at full saturation) and saturation bar (black to the hue
// at full value).
void SetPaintGradients(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 208);
  const float one = *At<f32_be>(0x82000A20);
  const float kPerStep = *At<f32_be>(0x820021C0);  // 1/255
  UiMovie* movie = TuningMovie();
  f32_be* hsv = At<f32_be>(frame.Local(96));
  const uint32_t rgb = frame.Local(112);
  hsv[3] = one;
  hsv[1] = one;
  hsv[2] = float(int32_t(screen->picked_value)) * kPerStep;
  hsv[0] = float(int32_t(screen->picked_hue));
  SetGradient(movie, 3, 255, frame.Local(96), rgb);
  hsv[2] = one;
  hsv[0] = float(int32_t(screen->picked_hue));
  hsv[1] = float(int32_t(screen->picked_saturation)) * kPerStep;
  SetGradient(movie, 4, 0, frame.Local(96), rgb);
}

namespace {

void Replay(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next) {
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, with_next, 0, 0, 0);
}

// `base` plus `step`, wrapping as the game's adds do.
int32_t Offset(int32_t base, int32_t step) { return int32_t(uint32_t(base) + uint32_t(step)); }

// A page's list of rows (ten at most) in movie 2: row k's named animation is
// `first` + k; the up and down arrows' are `first` + 10 and + 11.
struct RowList {
  int32_t first;
  const i32_be& row;
  const u32_be& wrapped;  // The last step wrapped around.
  // The rows' scene when they are scene animations (UiMovie::Play), -1 for
  // named animations.
  int32_t scene = -1;
  int32_t arrows = 10;  // The up and down arrows' animations: `first` + this and + this + 1.
};

void FinishRow(Guest& g, UiMovie* movie, const RowList& list, int32_t animation) {
  if (list.scene < 0) {
    UiMovieFinishNamed(g, movie, animation);
  } else {
    UiMovieFinish(g, movie, list.scene, animation);
  }
}

void PlayRow(Guest& g, UiMovie* movie, const RowList& list, int32_t animation) {
  if (list.scene < 0) {
    UiMoviePlayNamed(g, movie, animation, 1, 0, 0, 0);
  } else {
    UiMoviePlay(g, movie, list.scene, animation, 1u, 0u, 0u, 0u);
  }
}

void LoopRow(Guest& g, UiMovie* movie, const RowList& list, int32_t animation) {
  if (list.scene < 0) {
    UiMovieMoveNamedAnimation(movie, animation, true);  // LoopNamed
  } else {
    UiMovieLoop(movie, list.scene, animation);
  }
}

// The row left by a step and the current row: the left one stopped, the
// current one played and looped. `last_row` is the row left by a down step
// that wrapped.
template <typename LastRow>
void PlayRowStep(Guest& g, UiMovie* movie, const RowList& list, bool down, LastRow last_row) {
  int32_t left;
  if (list.wrapped != 0) {
    left = down ? Offset(last_row(), list.first) : list.first;
  } else {
    left = Offset(list.row, list.first + (down ? -1 : 1));
  }
  FinishRow(g, movie, list, left);
  const int32_t current = Offset(list.row, list.first);
  FinishRow(g, movie, list, current);
  PlayRow(g, movie, list, current);
  LoopRow(g, movie, list, current);
}

// A step to the list's current row: the arrow played (a wrapped step scrolls
// the list node back to the row instead), then the rows' step, and the same
// rows' step on `paired` (a second list of the same rows, with no arrows).
template <typename ListNode, typename LastRow>
void AnimateRowStep(Guest& g, UiMovie* movie, const TuningScreen* screen, const RowList& list,
                    bool down, ListNode list_node, LastRow last_row, const RowList* paired) {
  if (screen->refresh == 0) {
    return;
  }
  if (list.wrapped != 0) {
    FinishRow(g, movie, list, list.first + list.arrows);
    FinishRow(g, movie, list, list.first + list.arrows + 1);
    MovieNode* node = list_node();
    node->y = float(int32_t(uint32_t(int32_t(list.row)) * 40));
  } else {
    const int32_t arrow = list.first + list.arrows + (down ? 1 : 0);
    FinishRow(g, movie, list, arrow);
    PlayRow(g, movie, list, arrow);
  }
  PlayRowStep(g, movie, list, down, last_row);
  if (paired != nullptr) {
    PlayRowStep(g, movie, *paired, down, last_row);
  }
}

// All the list's rows and arrows stopped (row k of `paired` after row k).
void FinishRowList(Guest& g, UiMovie* movie, const RowList& list, const RowList* paired) {
  for (int32_t k = 0; k < 10; k++) {
    FinishRow(g, movie, list, list.first + k);
    if (paired != nullptr) {
      FinishRow(g, movie, *paired, paired->first + k);
    }
  }
  FinishRow(g, movie, list, list.first + list.arrows);
  FinishRow(g, movie, list, list.first + list.arrows + 1);
}

// A list page's movie step after its input: up and down step the rows, A and B
// stop them (and play what `accept` and `back` add).
template <typename ListNode, typename LastRow, typename Accept, typename Back>
void AnimateRowList(Guest& g, UiMovie* movie, const TuningScreen* screen, const RowList& list,
                    ListNode list_node, LastRow last_row, Accept accept, Back back,
                    const RowList* paired = nullptr) {
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    AnimateRowStep(g, movie, screen, list, false, list_node, last_row, paired);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    AnimateRowStep(g, movie, screen, list, true, list_node, last_row, paired);
  } else if (Pressed(g, mapper, kAccept)) {
    FinishRowList(g, movie, list, paired);
    accept(movie);
  } else if (Pressed(g, mapper, kBack)) {
    FinishRowList(g, movie, list, paired);
    back(movie);
  }
}

}  // namespace

// TuningScreen::AnimateLightGroups (sub_821E7E28): the light kit's group list
// (scene 36); B plays the items' return (982) and the car's view (1010).
void AnimateLightGroups(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {887, screen->light_kit_group, screen->unknown_30496},
      [&] { return FindNode(movie, 36, 0); }, [] { return 3; }, [](UiMovie*) {},
      [&](UiMovie* m) {
        Replay(g, m, 982, 1);
        Replay(g, m, 1010, 0);
      });
}

// TuningScreen::AnimateWheelParts (sub_821E71E8): the wheel parts' list
// (scene 27); A plays the part's brands page (401 on), B the items' return (966).
void AnimateWheelParts(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {389, screen->wheel_part, screen->unknown_25200},
      [&] { return FindNode(movie, 27, 0); }, [] { return 2; },
      [&](UiMovie* m) { Replay(g, m, Offset(screen->wheel_part, 401), 1); },
      [&](UiMovie* m) { Replay(g, m, 966, 1); });
}

// TuningScreen::AnimateInches (sub_821E7618): the inch-up list (the first child
// of scene 1's node 9; unknown_25232[0] its last row, [1] set when a step
// wrapped); B plays the brands' return (62).
void AnimateInches(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {20, screen->picked_inch_up, screen->unknown_25232[1]},
      [&] { return ChildNode(FindNode(movie, 1, 9), 0); },
      [&] { return int32_t(screen->unknown_25232[0]); }, [](UiMovie*) {},
      [&](UiMovie* m) { Replay(g, m, 62, 1); });
}

// TuningScreen::AnimateLightKinds (sub_821E82E0): a light group's kinds (scene
// 37); B plays the groups' return (984).
void AnimateLightKinds(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {926, screen->light_kit_kind, screen->unknown_30504},
      [&] { return FindNode(movie, 37, 0); }, [] { return 2; }, [](UiMovie*) {},
      [&](UiMovie* m) { Replay(g, m, 984, 1); });
}

// TuningScreen::InputLightGroups (sub_821ED670): the light kit's four groups:
// up and down step through them (wrapping), A opens the group's kinds, B goes
// back.
void InputLightGroups(Guest& g, TuningScreen* screen) {
  constexpr int32_t kLightGroups = 19;
  constexpr int32_t kLightKinds = 20;
  constexpr int32_t kOpenKinds = 12;
  constexpr int32_t kOpenItems = 2;
  constexpr int32_t kLastGroup = 3;
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    screen->light_kit_group = int32_t(uint32_t(int32_t(screen->light_kit_group)) - 1);
    // unknown_30496: set when the step wrapped around.
    screen->unknown_30496 = screen->light_kit_group < 0 ? 1 : 0;
    if (screen->light_kit_group < 0) {
      screen->light_kit_group = kLastGroup;
    }
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    screen->light_kit_group = int32_t(uint32_t(int32_t(screen->light_kit_group)) + 1);
    screen->unknown_30496 = screen->light_kit_group > kLastGroup ? 1 : 0;
    if (screen->light_kit_group > kLastGroup) {
      screen->light_kit_group = 0;
    }
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    screen->light_kit_kind = 0;
    GoForward(screen, kLightGroups, kLightKinds, kOpenKinds);
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kOpenItems);
  }
  AnimateLightGroups(g, screen);
}

// The category menu set for a page of `rows` rows, the cursor on the first.
void ResetMenuRows(MenuCursor* menu, int32_t rows) {
  ResetCursor(menu, rows - 1);
}

// TuningScreen::InputCategories (sub_821D4F10): the shop's main menu: up and
// down pick a category, A opens its items (the body's levels directly), B
// leaves the shop.
void InputCategories(Guest& g, TuningScreen* screen) {
  constexpr int32_t kMainMenu = 3;
  constexpr int32_t kItems = 4;
  constexpr int32_t kLevels = 5;
  constexpr int32_t kLeaving = 59;
  constexpr int32_t kOpenLevels = 3;
  constexpr int32_t kOpenItems = 2;
  constexpr int32_t kBody = 2;
  constexpr int32_t kAero = 4;
  ActionMapperEntry* mapper = PlayerMapper();
  MenuCursorUpdate(g, screen->category_menu);
  MenuCursor* menu = screen->category_menu;
  if (menu->moved == -1 || menu->moved == 1) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    screen->unknown_9740[0] = uint32_t(int32_t(menu->row));
    screen->category = int32_t(menu->row);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    if (screen->category == kBody) {
      const int32_t row = menu->row;
      screen->dialog_cursor = 0;
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      screen->state = kLevels;
      screen->level_count = 7;
      screen->unknown_9740[0] = uint32_t(row);
      screen->category = row;
      ResetMenuRows(menu, 7);
      PushHistory(screen, kMainMenu);
      QueueCommands(screen->pages, kOpenLevels, -1, screen->state);
    } else {
      screen->unknown_9740[0] = 0;
      screen->item = 0;
      screen->category = int32_t(menu->row);
      screen->item_count = uint8_t(CategoryItemCount(screen));
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      PushHistory(screen, kMainMenu);
      screen->state = kItems;
      ResetCommandQueue(screen->pages, kItems);
      if (screen->category == kAero) {
        screen->unknown_25104 = 0;
        screen->unknown_25100 = 0;
        menu->unknown_44 = 0;
        menu->unknown_56 = 0;
        menu->unknown_60 = 8;
      }
      ResetMenuRows(menu, screen->item_count);
      QueueCommands(screen->pages, kOpenItems, -1, screen->state);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    const int32_t row = menu->row;
    screen->state = kLeaving;
    screen->unknown_9740[0] = uint32_t(row);
    screen->category = row;
    ResetCommandQueue(screen->pages, kLeaving);
    ShowPage(screen->pages, screen->state);
    DecalImagesUnloadAll(g, &screen->decal_images);
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
  }
  game::MoveCategory(g, screen);  // TuningScreen::AnimateCategories
}

// A menu set for `count` rows with the cursor on `cursor`.
void SetMenuPage(MenuCursor* menu, uint32_t count, uint32_t cursor) {
  menu->first_row = 0;
  menu->last_row = int32_t(count - 1);
  menu->wraps = 1;
  menu->moved = 0;
  menu->row = int32_t(cursor);
  menu->previous_row = int32_t(cursor);
  menu->unknown_44 = 0;
  menu->unknown_56 = 0;
  menu->unknown_60 = 8;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
}

// The category menu reset to the page's rows and cursor.
void ResetMenuToPage(TuningScreen* screen) {
  const uint32_t count = TuningPageItemCount(screen);
  const uint32_t cursor = TuningPageCursor(screen);
  SetMenuPage(screen->category_menu, count, cursor);
}

// TuningScreen::InputWheelParts (sub_821EC6E0): the wheels' parts (both, the
// front, the rear): up and down pick one (wrapping), A opens the brands, B goes
// back to the items.
void InputWheelParts(Guest& g, TuningScreen* screen) {
  constexpr int32_t kWheelParts = 15;
  constexpr int32_t kBrands = 16;
  constexpr int32_t kOpenBrands = 8;
  constexpr int32_t kOpenItems = 2;
  constexpr int32_t kLastPart = 2;
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    screen->wheel_part = int32_t(uint32_t(int32_t(screen->wheel_part)) - 1);
    // unknown_25200: set when the step wrapped around.
    screen->unknown_25200 = screen->wheel_part < 0 ? 1 : 0;
    if (screen->wheel_part < 0) {
      screen->wheel_part = kLastPart;
    }
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    screen->wheel_part = int32_t(uint32_t(int32_t(screen->wheel_part)) + 1);
    screen->unknown_25200 = screen->wheel_part > kLastPart ? 1 : 0;
    if (screen->wheel_part > kLastPart) {
      screen->wheel_part = 0;
    }
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->wheel_brand = 0;
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    screen->unknown_25208 = 0;
    screen->brand_list_offset = 0;
    screen->unknown_25216 = 0;
    screen->wheel_model = 0;
    SetWheelListEnd(screen);
    GoForward(screen, kWheelParts, kBrands, kOpenBrands);
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
    ShowPricePanel(g, screen);
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    ResetMenuToPage(screen);
    QueueCommands(screen->pages, kOpenItems, -1, screen->state);
  }
  AnimateWheelParts(g, screen);
}

// Menu::StepList (sub_821CC708): MenuCursor::Update for a list longer than the
// rows shown. Up and down step the row and its place among the rows shown
// (unknown_48, its place before in unknown_52; kept from unknown_56 to unknown_60 - 1;
// a wrapped row, unknown_44, wraps it too); left and right set the side.
void MenuStepList(Guest& g, MenuCursor* menu) {
  ActionMapperEntry* mapper =
      Element<ActionMapperEntry>(kMapperEntries, *Element<u32_be>(kPlayerEntryIndex, menu->player));
  menu->previous_row = menu->row;
  menu->unknown_44 = 0;
  menu->side = 0;
  int32_t step = 0;
  if (Fired(g, mapper, kUp, kUpAlt)) {
    step = -1;
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    step = 1;
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    menu->side = -1;
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    menu->side = 1;
  }
  if (step != 0) {
    menu->row = Offset(menu->row, step);
    const uint32_t place = menu->unknown_48;
    menu->unknown_48 = uint32_t(Offset(int32_t(place), step));
    menu->unknown_52 = place;
  }
  const bool wraps = menu->wraps != 0;
  const int32_t row = menu->row, first = menu->first_row;
  if (wraps) {
    if (row < first || row > menu->last_row) {
      menu->unknown_44 = 1;
    }
    menu->row = row < first ? int32_t(menu->last_row) : row > menu->last_row ? first : row;
  } else {
    menu->row = row < first ? first : row > menu->last_row ? int32_t(menu->last_row) : row;
  }
  int32_t place = int32_t(menu->unknown_48);
  const int32_t lowest = int32_t(menu->unknown_56);
  const int32_t highest = Offset(int32_t(menu->unknown_60), -1);
  if (wraps && menu->unknown_44 == 1) {
    place = place < lowest ? highest : place > highest ? lowest : place;
  } else {
    place = place < lowest ? lowest : place > highest ? highest : place;
  }
  menu->unknown_48 = uint32_t(place);
  const int32_t now = menu->row, before = menu->previous_row;
  menu->moved = now > before ? 1 : now < before ? -1 : 0;
}

// TuningScreen::IsPickOwned (sub_821CB368): whether the menu's pick is owned:
// the level, type, option or wheel model the page shows (the tables as
// GetChoiceFlag reads them).
int32_t IsPickOwned(const TuningScreen* screen) {
  const uint32_t item = screen->item;
  uint32_t pick = 0;
  switch (int32_t(screen->category)) {
    case 0:
    case 1:
    case 2:
      pick = screen->level;
      break;
    case 3:
      pick = screen->option;  // On the level's row.
      break;
    case 4:
      pick = item == 4 ? screen->bonnet_choice : screen->type;  // Item 4 on the type's row.
      break;
    case 5:
      pick = item == 0 ? uint32_t(int32_t(screen->wheel_model)) : item == 1 ? screen->option : screen->type;
      break;
    case 6:
      if (item != 3) {
        pick = screen->type;
      } else if (screen->interior_3_mode == 0) {
        pick = uint32_t(int32_t(screen->unknown_33548));
      } else {
        pick = uint32_t(int32_t(screen->unknown_33572));  // On the meter row.
      }
      break;
  }
  return GetChoiceFlag(screen, pick);
}

// TuningScreen::MarkOwned (sub_821CB9D0): the menu's pick marked owned (the
// tables IsPickOwned reads): power items 0 and 1 and the body own every level
// up to the pick, the tires' level and option is owned for all three tire items.
void MarkOwned(TuningScreen* screen) {
  if (tuning_addons::MarkOwned(screen)) {
    return;  // an addon part: owned in the parts catalog, not the stock tables
  }
  TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  auto mark = [](i32_be* table, uint32_t index) { *Element<i32_be>(AddressOf(table), index) = 1; };
  switch (int32_t(screen->category)) {
    case 0:
      if (item == 0 || item == 1) {
        for (int32_t level = 0; level <= int32_t(screen->level); level++) {
          const uint32_t price_class = uint32_t(int32_t(t.price_class));
          if (item == 0) {
            mark(t.power_owned[0], price_class * 10 + uint32_t(level));
          } else {
            mark(t.power_1_owned[0], price_class * 7 + uint32_t(level));
          }
        }
      } else if (item == 2) {
        mark(t.power_2_owned, screen->level);
      } else if (item == 3) {
        mark(t.power_3_owned, screen->level);
      }
      break;
    case 1:
      if (item < 3) {
        mark(t.train[item].owned, screen->level);
      } else if (item == 3) {
        mark(t.train_3_owned, screen->level);
      } else if (item == 4) {
        mark(t.train_4.owned, screen->level);
      }
      break;
    case 2:
      for (int32_t level = 0; level <= int32_t(screen->level); level++) {
        mark(t.body.owned, uint32_t(level));
      }
      break;
    case 3:
      if (item < 3) {
        mark(t.tire_owned[0], uint32_t(screen->level) * 3 + screen->option);
        mark(t.tires[0].owned[0], uint32_t(screen->level) * 3 + screen->option);
        mark(t.tires[1].owned[0], uint32_t(screen->level) * 3 + screen->option);
      }
      break;
    case 4:
      if (item < 3) {
        mark(t.aero[item].owned, screen->type);
      } else if (item == 3) {
        mark(t.aero_3.owned, screen->type);
      } else if (item == 4) {
        mark(t.aero_4_owned[0], uint32_t(screen->type) * 2 + screen->bonnet_choice);
      } else if (item < 9) {
        mark(t.aero_5_to_8[item - 5].owned, screen->type);
      } else if (item == 9) {
        mark(t.aero_9_owned, screen->type);
      }
      break;
    case 5:
      if (item == 0) {
        tuning_addons::OwnedEntry(screen, uint32_t(int32_t(screen->wheel_brand)),
                                  uint32_t(int32_t(screen->wheel_model))) = 1;
      } else if (item == 1) {
        mark(t.exterior_1.owned, screen->option);
      } else if (item == 2) {
        mark(t.exterior_2.owned, screen->type);
      } else if (item == 3) {
        mark(t.exterior_3.owned, screen->type);
      }
      break;
    case 6:
      if (item == 0) {
        mark(t.interior_0_owned, screen->type);
      } else if (item == 1) {
        mark(t.interior_1.owned, screen->type);
      } else if (item == 2) {
        mark(t.interior_2.owned, screen->type);
      } else if (item == 3) {
        if (screen->interior_3_mode == 0) {
          mark(t.accessory_owned, uint32_t(int32_t(screen->unknown_33548)));
        } else if (screen->interior_3_mode == 1) {
          mark(t.meter_owned[0], uint32_t(int32_t(screen->unknown_33564)) * 5 +
                                     uint32_t(int32_t(screen->unknown_33572)));
        }
      }
      break;
  }
}

namespace {

// The dialogs a list page opens on a part (TuningScreen::state), and their command.
constexpr int32_t kBuyDialog = 9;
constexpr int32_t kNoMoneyDialog = 10;
constexpr int32_t kOwnedDialog = 11;
constexpr int32_t kOpenDialog = 63;

// The category menu for the buy dialog's two rows, the cursor on the dialog's.
void ResetBuyMenu(TuningScreen* screen, MenuCursor* menu) {
  menu->row = screen->dialog_cursor;
  menu->previous_row = screen->dialog_cursor;
  menu->unknown_44 = 0;
  menu->unknown_56 = 0;
  menu->unknown_60 = 8;
  menu->first_row = 0;
  menu->last_row = 1;
  menu->wraps = 1;
  menu->moved = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
}

// The pick's dialog opened (already owned, too dear, or to buy). `pick` runs
// once the pick is looked up, before the dialog.
template <typename Pick>
void ShowPartDialog(TuningScreen* screen, Pick pick) {
  if (IsPickOwned(screen) != 0) {
    pick();
    screen->dialog_cursor = 0;
    screen->state = kOwnedDialog;
    ResetCommandQueue(screen->pages, kOwnedDialog);
    ResetCursor(screen->category_menu, 1);
  } else if (const int32_t price = GetPrice(screen); pick(), screen->money < price) {
    screen->state = kNoMoneyDialog;
    ResetCommandQueue(screen->pages, kNoMoneyDialog);
    ResetCursor(screen->category_menu, 0);
  } else {
    screen->dialog_cursor = 0;
    screen->state = kBuyDialog;
    ResetCommandQueue(screen->pages, kBuyDialog);
    ResetBuyMenu(screen, screen->category_menu);
  }
  QueueCommands(screen->pages, kOpenDialog, -1, screen->state);
}

// The pick on page `from` accepted: its dialog opened (already owned, too dear,
// or to buy). `pick` runs once the pick is looked up, before the dialog.
template <typename Pick>
void OpenPartDialog(Guest&, TuningScreen* screen, int32_t from, Pick pick) {
  ShowPartDialog(screen, pick);
  screen->refresh = 1;
  PushHistory(screen, from);
}

// A step of `step` (1 or -1) on a list of rows 0 to `last`, wrapping
// around (`wrapped` set when it did).
void StepRow(Guest& g, TuningScreen* screen, i32_be& row, u32_be& wrapped, int32_t last,
             int32_t step) {
  PlayMenuSound(g, kSoundMove);
  const int32_t next = Offset(row, step);
  screen->refresh = 1;
  row = next;
  if (step < 0 ? next < 0 : next > last) {
    row = step < 0 ? last : 0;
    wrapped = 1;
  } else {
    wrapped = 0;
  }
}

}  // namespace

// TuningScreen::InputInches (sub_821ED1F8): the wheels' inch-up list: up and
// down pick (wrapping), A opens the pick's dialog, B goes back to the brands;
// the stand shows the pick.
void InputInches(Guest& g, TuningScreen* screen) {
  constexpr int32_t kInches = 17;
  constexpr int32_t kOpenBrands = 8;
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_25232[0]: the list's last row; [1] set when a step wrapped.
  const int32_t last_row = int32_t(screen->unknown_25232[0]);
  bool preview = true;
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepRow(g, screen, screen->picked_inch_up, screen->unknown_25232[1], last_row, -1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepRow(g, screen, screen->picked_inch_up, screen->unknown_25232[1], last_row, 1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    OpenPartDialog(g, screen, kInches, [] {});
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kOpenBrands);
  } else {
    preview = false;
  }
  if (preview) {
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
  }
  AnimateInches(g, screen);
}

// TuningScreen::InputOptions (sub_821D65A0): an item's options (a color,
// hardness or door type) on the category menu: A opens the option's dialog,
// B goes back to the item's page (the tires' levels replayed).
void InputOptions(Guest& g, TuningScreen* screen) {
  constexpr int32_t kOptions = 8;
  constexpr int32_t kOpenLevels = 3;
  constexpr int32_t kTires = 3;
  ActionMapperEntry* mapper = PlayerMapper();
  MenuCursorUpdate(g, screen->category_menu);
  // unknown_9740[1]: the options' row.
  auto pick_row = [&] {
    const int32_t row = screen->category_menu->row;
    screen->unknown_9740[1] = uint32_t(row);
    screen->option = uint8_t(row);
  };
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    pick_row();
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    OpenPartDialog(g, screen, kOptions, pick_row);
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    if (screen->category == kCategoryExterior && screen->item == 1) {
      screen->unknown_9732 = 1;
    }
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    ResetMenuToPage(screen);
    if (screen->category == kTires) {
      QueueCommands(screen->pages, kOpenLevels, -1, screen->state);
    }
  }
  MoveOption(g, screen);
}

void AnimateInteriorList(Guest& g, TuningScreen* screen);  // Below.

// TuningScreen::InputInteriorList (sub_821EECE8): interior item 3's list (row
// 0 removes, the others pick an accessory or meter): up and down pick
// (wrapping), A opens the remove dialog or the row's page, B goes back.
void InputInteriorList(Guest& g, TuningScreen* screen) {
  constexpr int32_t kInteriorList = 54;
  constexpr int32_t kRowPage = 55;
  constexpr int32_t kRemoveDialog = 14;
  constexpr int32_t kOpenRowPage = 56;
  constexpr int32_t kOpenRemoveDialog = 63;
  constexpr int32_t kLastRow = 3;
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_33548: the list's row; unknown_33552 set when a step wrapped.
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepRow(g, screen, screen->unknown_33548, screen->unknown_33552, kLastRow, -1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepRow(g, screen, screen->unknown_33548, screen->unknown_33552, kLastRow, 1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    if (screen->unknown_33548 == 0) {
      screen->unknown_9672 = 0;
      GoForward(screen, kInteriorList, kRemoveDialog, kOpenRemoveDialog);
    } else {
      screen->unknown_33556 = 0;
      GoForward(screen, kInteriorList, kRowPage, kOpenRowPage);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->unknown_9732 = 1;
    screen->refresh = 1;
    GoBack(screen, kInteriorList);
  }
  AnimateInteriorList(g, screen);
}

// TuningScreen::InputLightKinds (sub_821ED938): a light group's kinds (0, 1,
// 2 remove): up and down pick (wrapping), A opens the kind's page with the
// group's fitted values (or the defaults, 180), or the remove dialog; B goes
// back to the groups.
void InputLightKinds(Guest& g, TuningScreen* screen) {
  constexpr int32_t kLightKinds = 20;
  constexpr int32_t kKind0 = 21;
  constexpr int32_t kKind1 = 22;
  constexpr int32_t kRemoveDialog = 14;
  constexpr int32_t kOpenKind0 = 13;
  constexpr int32_t kOpenKind1 = 14;
  constexpr int32_t kOpenRemoveDialog = 63;
  constexpr int32_t kOpenGroups = 11;
  constexpr int32_t kLastKind = 2;
  constexpr int32_t kNoGroup = 3;  // The last group has no values of its own.
  constexpr int32_t kDefault = 180;
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepRow(g, screen, screen->light_kit_kind, screen->unknown_30504, kLastKind, -1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepRow(g, screen, screen->light_kit_kind, screen->unknown_30504, kLastKind, 1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    PushHistory(screen, kLightKinds);
    // The groups' fitted values (unknown_30580 and unknown_30628 by group: kind
    // 0's flag, its colors and two values; kind 1's flag and three values).
    const int32_t group = screen->light_kit_group;
    auto value = [&](uint32_t table, uint32_t k) {
      return int32_t(*Element<i32_be>(table, uint32_t(group) + k * 4));
    };
    const uint32_t fitted = AddressOf(screen->unknown_30628);
    const int32_t kind = screen->light_kit_kind;
    if (kind == 0) {
      int32_t third = kDefault;
      if (group != kNoGroup && value(AddressOf(screen->unknown_30580), 0) != 0) {
        screen->light_kit_a_row = 0;
        screen->light_kit_a[0] = value(AddressOf(screen->light_kit_colors_a), 0);
        screen->light_kit_a[1] = value(AddressOf(screen->light_kit_colors_b), 0);
        third = value(fitted, 0);
      } else {
        screen->light_kit_a[0] = kDefault;
        screen->light_kit_a_row = 0;
        screen->light_kit_a[1] = kDefault;
      }
      screen->unknown_30528[0] = 0;
      screen->light_kit_a[2] = third;
      const int32_t color = value(fitted, 1);
      screen->unknown_30528[1] = 0;
      screen->unknown_30528[3] = 0;
      screen->state = kKind0;
      screen->light_kit_a[3] = color;
      screen->unknown_30528[2] = uint32_t(color);
      ResetCommandQueue(screen->pages, kKind0);
      QueueCommands(screen->pages, kOpenKind0, -1, screen->state);
    } else if (kind == 1) {
      int32_t second = kDefault;
      if (group != kNoGroup && value(fitted, 2) != 0) {
        screen->light_kit_b_row = 0;
        screen->light_kit_b[0] = value(fitted, 3);
        second = value(fitted, 4);
      } else {
        screen->light_kit_b_row = 0;
        screen->light_kit_b[0] = 0;
      }
      screen->light_kit_b[1] = second;
      screen->unknown_30560[0] = 0;
      const int32_t color = value(fitted, 5);
      screen->unknown_30560[2] = uint32_t(int32_t(screen->light_kit_b[0]));
      screen->unknown_30560[1] = 0;
      screen->unknown_30560[4] = 0;
      screen->light_kit_b[2] = color;
      screen->state = kKind1;
      screen->unknown_30560[3] = uint32_t(color);
      ResetCommandQueue(screen->pages, kKind1);
      QueueCommands(screen->pages, kOpenKind1, -1, screen->state);
    } else if (kind == 2) {
      screen->state = kRemoveDialog;
      screen->unknown_9672 = 0;
      ResetCommandQueue(screen->pages, kRemoveDialog);
      QueueCommands(screen->pages, kOpenRemoveDialog, -1, screen->state);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kOpenGroups);
  }
  AnimateLightKinds(g, screen);
}

namespace {

// The interior's slot pages: unknown_33576[0] is the slot picked (0 to 4),
// [1] set when a step wrapped around.
constexpr int32_t kLastSlot = 4;

void StepSlot(Guest& g, TuningScreen* screen, int32_t step) {
  PlayMenuSound(g, kSoundMove);
  screen->refresh = 1;
  const int32_t slot = int32_t(uint32_t(screen->unknown_33576[0]) + uint32_t(step));
  screen->unknown_33576[0] = uint32_t(slot);
  const bool wrapped = step < 0 ? slot < 0 : slot > kLastSlot;
  if (wrapped) {
    screen->unknown_33576[0] = uint32_t(step < 0 ? kLastSlot : 0);
  }
  screen->unknown_33576[1] = wrapped ? 1 : 0;
}

// Up and down (wrapping) on a slot page; true when one was taken.
bool InputSlotSteps(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper) {
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepSlot(g, screen, -1);
    return true;
  }
  if (Fired(g, mapper, kDown, kDownAlt)) {
    StepSlot(g, screen, 1);
    return true;
  }
  return false;
}

constexpr int32_t kSlotMenu = 56;
constexpr int32_t kOpenSlotMenu = 57;
constexpr uint32_t kSoundRefused = 3;

}  // namespace

void AnimateSlots(Guest& g, TuningScreen* screen);  // Below.
void SetCurrentChoice(Guest& g, TuningScreen* screen);  // Below.

// TuningScreen::InputPickSlot (sub_821EFAA0): the meter slots: up and down pick
// one, A puts the choice in it (when the slot is free to use), B goes back
// without; both return to the slot menu.
void InputPickSlot(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  if (InputSlotSteps(g, screen, mapper)) {
  } else if (Pressed(g, mapper, kAccept)) {
    if (TuningSlotAvailable(screen, int32_t(screen->unknown_33576[0])) != 0) {
      PlayMenuSound(g, kSoundAccept);
      screen->refresh = 1;
      screen->unknown_9720 = 0;
      int32_t state;
      do {
        screen->history_depth = uint8_t(screen->history_depth - 1);
        state = *Element<i32_be>(AddressOf(screen->history), screen->history_depth);
        screen->state = state;
      } while (state != kSlotMenu);
      ResetCommandQueue(screen->pages, state);
      QueueCommands(screen->pages, kOpenSlotMenu, -1, screen->state);
      SetCurrentChoice(g, screen);
    } else {
      PlayMenuSound(g, kSoundRefused);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->unknown_9732 = 1;
    screen->refresh = 1;
    screen->unknown_9720 = 0;
    int32_t state;
    do {
      screen->history_depth = uint8_t(screen->history_depth - 1);
      state = *Element<i32_be>(AddressOf(screen->history), screen->history_depth);
      screen->state = state;
    } while (state != kSlotMenu);
    ResetCommandQueue(screen->pages, state);
    QueueCommands(screen->pages, kOpenSlotMenu, -1, screen->state);
  }
  AnimateSlots(g, screen);
}

// TuningScreen::InputRemoveSlot (sub_821EFDD8): the meter slots to empty: up
// and down pick one, A asks to remove a filled one, B goes back.
void InputRemoveSlot(Guest& g, TuningScreen* screen) {
  constexpr int32_t kRemoveSlots = 58;
  constexpr int32_t kRemoveDialog = 14;
  constexpr int32_t kOpenRemoveDialog = 63;
  ActionMapperEntry* mapper = PlayerMapper();
  if (InputSlotSteps(g, screen, mapper)) {
  } else if (Pressed(g, mapper, kAccept)) {
    const int32_t slot = int32_t(screen->unknown_33576[0]);
    if (TuningSlotAvailable(screen, slot) != 0 &&
        *Element<i32_be>(AddressOf(screen->parts.meter_slots), uint32_t(screen->unknown_33576[0])) != -1) {
      PlayMenuSound(g, kSoundAccept);
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      screen->unknown_9672 = 0;
      GoForward(screen, kRemoveSlots, kRemoveDialog, kOpenRemoveDialog);
    } else {
      PlayMenuSound(g, kSoundRefused);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kOpenSlotMenu);
  }
  AnimateSlots(g, screen);
}


namespace {

// The page goes back to the state before it with the category menu reset to
// that page, and queues `command`.
void GoBackToPage(TuningScreen* screen, int32_t command) {
  screen->history_depth = uint8_t(screen->history_depth - 1);
  screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
  ResetCommandQueue(screen->pages, screen->state);
  ResetMenuToPage(screen);
  QueueCommands(screen->pages, command, -1, screen->state);
}

}  // namespace

// TuningScreen::PlaceInteriorMarks (sub_821F15E8): the meter page's five marks
// (scene 2's nodes 4 to 8) placed for the garage car: its pairs 0 to 2, then
// pairs 3 and 4, or 5 and 6 once the body's level is 3 or more.
void PlaceInteriorMarks(TuningScreen* screen) {
  constexpr int32_t kRaisedBodyLevel = 3;
  UiMovie* movie = TuningMovie();
  const uint32_t car_id = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id;
  const InteriorMarks::Mark* marks = tables::kInteriorMarks[car_id].marks;
  auto place = [&](int32_t index, uint32_t mark) {
    MovieNode* node = FindNode(movie, 2, index);
    node->x = float(int32_t(marks[mark].x));
    node->y = float(int32_t(marks[mark].y));
  };
  place(4, 0);
  place(5, 1);
  place(6, 2);
  const uint32_t last = screen->parts.body.current >= kRaisedBodyLevel ? 5 : 3;
  place(7, last);
  place(8, last + 1);
}

// TuningScreen::AnimateInteriorModes (sub_821E9F08): interior item 3's two
// modes (scene 27's rows); B plays the items' return (1004).
void AnimateInteriorModes(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {2, screen->interior_3_mode, screen->unknown_33544, 27},
      [&] { return FindNode(movie, 27, 0); }, [] { return 1; }, [](UiMovie*) {},
      [&](UiMovie* m) { Replay(g, m, 1004, 0); });
}

// TuningScreen::InputInteriorModes (sub_821F3EB8): interior item 3's modes (0
// the accessories, 1 the meters): up and down pick (wrapping), A opens the
// mode's list (the meters' marks placed first), B goes back to the items.
void InputInteriorModes(Guest& g, TuningScreen* screen) {
  constexpr int32_t kInteriorModes = 53;
  constexpr int32_t kAccessoryList = 54;
  constexpr int32_t kOpenAccessoryList = 55;
  constexpr int32_t kMeterPage = 56;
  constexpr int32_t kOpenMeterPage = 57;
  constexpr int32_t kLastMode = 1;
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_33544: set when a step wrapped.
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepRow(g, screen, screen->interior_3_mode, screen->unknown_33544, kLastMode, -1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepRow(g, screen, screen->interior_3_mode, screen->unknown_33544, kLastMode, 1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    if (screen->interior_3_mode == 0) {
      screen->unknown_33548 = 0;
      GoForward(screen, kInteriorModes, kAccessoryList, kOpenAccessoryList);
    } else if (screen->interior_3_mode == 1) {
      PlaceInteriorMarks(screen);
      screen->unknown_33564 = 0;
      GoForward(screen, kInteriorModes, kMeterPage, kOpenMeterPage);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBackToPage(screen, kOpenItems);
  }
  AnimateInteriorModes(g, screen);
}


// TuningScreen::AnimateInteriorList (sub_821EA498): interior item 3's list
// (rows 489 on, with a second set at 428 stepped alongside; the list node the
// first child of scene 28's node 1). A plays the row's page (501, 444 on) and
// its mark (455 on for the car's current choice, 465 otherwise); B plays the
// modes' return (1003).
void AnimateInteriorList(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  const RowList second{428, screen->unknown_33548, screen->unknown_33552};
  AnimateRowList(
      g, movie, screen, {489, screen->unknown_33548, screen->unknown_33552},
      [&] { return ChildNode(FindNode(movie, 28, 1), 0); }, [] { return 3; },
      [&](UiMovie* m) {
        Replay(g, m, Offset(screen->unknown_33548, 501), 1);
        Replay(g, m, Offset(screen->unknown_33548, 444), 1);
        if (GetCurrentChoice(screen) == screen->unknown_33548) {
          Replay(g, m, Offset(screen->unknown_33548, 455), 0);
        } else {
          Replay(g, m, 465, 0);
        }
      },
      [&](UiMovie* m) { Replay(g, m, 1003, 0); }, &second);
}

// TuningScreen::AnimateInteriorOptions (sub_821EAB78): an interior list row's
// page (rows 771 on, arrows 779 and 780; the list node scene 32's node 1).
// B plays the list's row again (501 and 444 on), its mark (476 on for the
// car's current choice, 486 otherwise) and the list's return (1000).
void AnimateInteriorOptions(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  AnimateRowList(
      g, movie, screen, {771, screen->unknown_33556, screen->unknown_33560, -1, 8},
      [&] { return FindNode(movie, 32, 1); }, [] { return 5; }, [](UiMovie*) {},
      [&](UiMovie* m) {
        Replay(g, m, Offset(screen->unknown_33548, 515), 1);
        Replay(g, m, Offset(screen->unknown_33548, 466), 1);
        if (GetCurrentChoice(screen) == screen->unknown_33548) {
          Replay(g, m, Offset(screen->unknown_33548, 476), 1);
        } else {
          Replay(g, m, 486, 1);
        }
        Replay(g, m, 1000, 0);
      });
}

// TuningScreen::InputInteriorOptions (sub_821EF058): an interior list row's
// page: up and down pick (rows 0 to 5, wrapping), A opens the pick's dialog
// (the page kept in the history first), B goes back to the list.
void InputInteriorOptions(Guest& g, TuningScreen* screen) {
  constexpr int32_t kRowPage = 55;
  constexpr int32_t kOpenList = 55;
  constexpr int32_t kLastRow = 5;
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_33556: the page's row; unknown_33560 set when a step wrapped.
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepRow(g, screen, screen->unknown_33556, screen->unknown_33560, kLastRow, -1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepRow(g, screen, screen->unknown_33556, screen->unknown_33560, kLastRow, 1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    PushHistory(screen, kRowPage);
    ShowPartDialog(screen, [] {});
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kOpenList);
  }
  AnimateInteriorOptions(g, screen);
}


namespace {

// The meter slots' page in movie 2: the slot rows (named animations 74 on,
// arrows 84 and 85) and their marks (111 on) step together; scene 2's node 0
// holds the list (child 0) and the slots' pictures (child slot + 5).
constexpr int32_t kSlotRows = 74;
constexpr int32_t kSlotMarks = 111;

// A step to the slot picked. A slot not free to use isn't played: the row left
// stays stopped and its picture is dimmed.
void AnimateSlotStep(Guest& g, UiMovie* movie, TuningScreen* screen, const RowList& rows,
                     const RowList& marks, bool down) {
  constexpr uint32_t kDimmedAlpha = 0x82002A18;  // 0.7
  if (screen->refresh == 0) {
    return;
  }
  const int32_t slot = int32_t(screen->unknown_33576[0]);
  if (rows.wrapped != 0) {
    FinishRow(g, movie, rows, kSlotRows + 10);
    FinishRow(g, movie, rows, kSlotRows + 11);
    MovieNode* list = ChildNode(FindNode(movie, 2, 0), 0);
    list->y = float(int32_t(uint32_t(slot) * 40));
  } else {
    const int32_t arrow = kSlotRows + (down ? 11 : 10);
    FinishRow(g, movie, rows, arrow);
    PlayRow(g, movie, rows, arrow);
  }
  if (TuningSlotAvailable(screen, int32_t(screen->unknown_33576[0])) != 0) {
    PlayRowStep(g, movie, rows, down, [] { return kLastSlot; });
  } else {
    int32_t left;
    if (rows.wrapped != 0) {
      left = down ? kLastSlot : 0;
    } else {
      left = Offset(rows.row, down ? -1 : 1);
    }
    FinishRow(g, movie, rows, Offset(left, kSlotRows));
    FinishRow(g, movie, rows, Offset(rows.row, kSlotRows));
    MovieNode* picture = ChildNode(FindNode(movie, 2, 0), uint32_t(Offset(left, 5)));
    picture->alpha = *At<f32_be>(kDimmedAlpha);
  }
  PlayRowStep(g, movie, marks, down, [] { return kLastSlot; });
}

}  // namespace

// TuningScreen::AnimateSlots (sub_821EBFF8): the meter slots' page: up and
// down step the slots; A on a slot free to use (a filled one on the remove
// page, meter row 4) stops the lists, and outside the remove page plays the
// slot menu's return (144, 1011), as B does.
void AnimateSlots(Guest& g, TuningScreen* screen) {
  constexpr int32_t kRemoveRow = 4;  // The meter page's row that empties slots.
  UiMovie* movie = TuningMovie();
  const RowList rows{kSlotRows, *reinterpret_cast<const i32_be*>(&screen->unknown_33576[0]),
                     screen->unknown_33576[1]};
  const RowList marks{kSlotMarks, rows.row, rows.wrapped};
  auto play_return = [&] {
    Replay(g, movie, 144, 1);
    Replay(g, movie, 1011, 0);
  };
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    AnimateSlotStep(g, movie, screen, rows, marks, false);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    AnimateSlotStep(g, movie, screen, rows, marks, true);
  } else if (Pressed(g, mapper, kAccept)) {
    if (TuningSlotAvailable(screen, int32_t(screen->unknown_33576[0])) == 0) {
      return;
    }
    if (screen->unknown_33564 != kRemoveRow) {
      FinishRowList(g, movie, rows, &marks);
      play_return();
    } else if (*Element<i32_be>(AddressOf(screen->parts.meter_slots), screen->unknown_33576[0]) != -1) {
      FinishRowList(g, movie, rows, &marks);
    }
  } else if (Pressed(g, mapper, kBack)) {
    FinishRowList(g, movie, rows, &marks);
    play_return();
  }
}


// TuningScreen::SetCurrentChoice (sub_821E01B0): the menu's pick (the page
// cursors, or the wheel, interior list or meter pages' rows) made the item's
// current choice in the part tables, as GetCurrentChoice reads them.
void SetCurrentChoice(Guest& g, TuningScreen* screen) {
  TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  const int32_t level = screen->level;
  const int32_t type = screen->type;
  auto by_class = [&](i32_be* table) -> i32_be& {
    return *Element<i32_be>(AddressOf(table), uint32_t(int32_t(t.price_class)));
  };
  switch (int32_t(screen->category)) {
    case 0:
      if (item == 0) {
        by_class(t.power_current) = level;
      } else if (item == 1) {
        by_class(t.power_1_current) = level;
      } else if (item == 2) {
        t.unknown_35024 = type;
        t.power_2_current = level;
      } else if (item == 3) {
        t.power_3_current = level;
      }
      break;
    case 1:
      if (item < 3) {
        t.train[item].current = level;
      } else if (item == 3) {
        // unknown_35496: the bonnet choice with a level above 0.
        t.train_3_current = level;
        t.unknown_35496 = level == 0 ? 0 : int32_t(screen->bonnet_choice);
      } else if (item == 4) {
        t.train_4.current = level;
      }
      break;
    case 2:
      t.body.current = level;
      break;
    case 3: {
      // The tires: each item's level and option (unknown_35824 and each
      // item's unknown_64 hold the option); item 0 sets all three.
      const int32_t option = screen->option;
      if (item == 0) {
        t.tire_current = level;
        t.unknown_35824 = option;
        t.tires[0].current = level;
        t.tires[0].unknown_64 = option;
        t.tires[1].current = level;
        t.tires[1].unknown_64 = option;
      } else if (item < 3) {
        t.tire_current = 0;
        t.unknown_35824 = 0;
        t.tires[item - 1].current = level;
        t.tires[item - 1].unknown_64 = option;
      }
      break;
    }
    case 4:
      if (item < 3) {
        t.aero[item].current = type;
      } else if (item == 3) {
        t.aero_3.current = type;
      } else if (item == 4) {
        // The bonnet: unknown_36368 its type; with a type, the choice and
        // option go to aero_4_current and unknown_36376.
        t.unknown_36368 = type;
        if (type == 0) {
          t.unknown_36376 = 0;
          t.aero_4_current = 0;
        } else {
          t.aero_4_current = screen->bonnet_choice;
          t.unknown_36376 = screen->option;
        }
      } else if (item < 9) {
        t.aero_5_to_8[item - 5].current = type;
      } else if (item == 9) {
        t.aero_9_current = type;
        // The original's 96-byte frame, under SetAeroAvailability's records.
        guest::StackFrame frame(g.ctx, 96);
        SetAeroAvailability(g, screen);
      }
      break;
    case 5:
      if (item == 0) {
        // The wheels: all three entries set for part 0 (both), otherwise the
        // part's (and the both entries cleared).
        if (screen->wheel_part == 0) {
          for (uint32_t part = 0; part < 3; part++) {
            screen->wheel_current[part] =
                WheelNumber(uint32_t(int32_t(screen->wheel_brand)), screen->wheel_model);
            screen->wheel_inch_up[part] = screen->picked_inch_up;
          }
        } else {
          const uint32_t part = uint32_t(int32_t(screen->wheel_part));
          screen->wheel_current[0] = 0;
          screen->wheel_inch_up[0] = 0;
          *Element<i32_be>(AddressOf(screen->wheel_current), part) =
              WheelNumber(uint32_t(int32_t(screen->wheel_brand)), screen->wheel_model);
          *Element<i32_be>(AddressOf(screen->wheel_inch_up), uint32_t(int32_t(screen->wheel_part))) =
              screen->picked_inch_up;
        }
      } else if (item == 1) {
        t.exterior_1.current = screen->option;
      } else if (item == 2) {
        t.exterior_2.current = type;
      } else if (item == 3) {
        t.exterior_3.current = type;
      }
      break;
    case 6:
      if (item == 0) {
        t.unknown_36712 = screen->bonnet_choice;
        t.interior_0_current = type;
      } else if (item == 1) {
        t.interior_1.current = type;
      } else if (item == 2) {
        t.interior_2.current = type;
      } else if (item == 3) {
        if (screen->interior_3_mode == 0) {
          // The accessory row priced and its page's row.
          t.accessory_current = screen->unknown_33548;
          t.unknown_33620 = screen->unknown_33556;
        } else if (screen->interior_3_mode == 1) {
          // The meter slot picked gets the meter's kind * 10 + variant.
          *Element<i32_be>(AddressOf(t.meter_slots), screen->unknown_33576[0]) =
              int32_t(uint32_t(int32_t(screen->unknown_33564)) * 10 +
                      uint32_t(int32_t(screen->unknown_33572)));
        }
      }
      break;
  }
}


namespace {

// The level and type pages (states 5 to 8): the page left for the item's
// types (6), the bonnet's choices (7) or the tires' options (8), and their
// commands.
constexpr int32_t kLevelPage = 5;
constexpr int32_t kTypePage = 6;
constexpr int32_t kChoicePage = 7;
constexpr int32_t kOptionPage = 8;

// The category menu stepped: power item 0 and power train item 4 have more
// levels than rows shown (Menu::StepList).
// Power item 0 and power train item 4 step through a scrolled list, and a
// list of addon parts past ten rows too (game/tuning_addons.h).
void UpdateLevelMenu(Guest& g, TuningScreen* screen) {
  if (tuning_addons::ScrollsLevels(screen)) {
    MenuStepList(g, screen->category_menu);
  } else {
    MenuCursorUpdate(g, screen->category_menu);
  }
}

// The menu's row picked as the level (unknown_9740[1] keeps the row).
void PickLevel(TuningScreen* screen) {
  const int32_t row = screen->category_menu->row;
  screen->unknown_9740[1] = uint32_t(row);
  screen->level = uint8_t(row);
}

// The level page goes on to `state` with `command`; the menu set by `set_menu`.
template <typename SetMenu>
void OpenLevelPage(TuningScreen* screen, int32_t state, int32_t command, SetMenu set_menu) {
  screen->state = state;
  PickLevel(screen);
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  ResetCommandQueue(screen->pages, state);
  set_menu(screen->category_menu);
  QueueCommands(screen->pages, command, -1, screen->state);
}

}  // namespace

// TuningScreen::InputLevels (sub_821D5260): an item's levels on the category
// menu: a step picks the level; A on an available level opens its types,
// choices or options page, or its dialog; B goes back.
void InputLevels(Guest& g, TuningScreen* screen) {
  constexpr int32_t kOpenTypes = 4;
  constexpr int32_t kOpenChoices = 5;
  constexpr int32_t kOpenOptions = 6;
  constexpr int32_t kOpenBodyItems = 0;
  constexpr int32_t kTires = 3;
  constexpr int32_t kBody = 2;
  constexpr uint8_t kTypeCount = 5;
  constexpr uint8_t kChoiceCount = 5;
  constexpr uint8_t kOptionCount = 3;
  ActionMapperEntry* mapper = PlayerMapper();
  UpdateLevelMenu(g, screen);
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    // unknown_25100: the menu's place among the rows shown (its unknown_48);
    // unknown_25104 the one before.
    const uint32_t place = screen->unknown_25100;
    PickLevel(screen);
    screen->unknown_25104 = place;
    screen->unknown_25100 = screen->category_menu->unknown_48;
  } else if (Pressed(g, mapper, kAccept)) {
    if (IsItemAvailable(screen, screen->level) == 0) {
      PlayMenuSound(g, kSoundRefused);
    } else {
      PlayMenuSound(g, kSoundAccept);
      const int32_t category = screen->category;
      if (category == 0 && screen->item == 2) {
        screen->type = 0;
        screen->type_count = kTypeCount;
        OpenLevelPage(screen, kTypePage, kOpenTypes, [&](MenuCursor* menu) {
          SetMenuPage(menu, screen->type_count, screen->type);
        });
      } else if (category == 1 && screen->item == 3 && screen->level >= 1) {
        screen->bonnet_choice = 0;
        screen->row_count = kChoiceCount;
        OpenLevelPage(screen, kChoicePage, kOpenChoices,
                      [&](MenuCursor* menu) { ResetMenuRows(menu, screen->row_count); });
      } else if (category == kTires && screen->level != 0) {
        screen->option_count = kOptionCount;
        screen->option = 0;
        OpenLevelPage(screen, kOptionPage, kOpenOptions,
                      [&](MenuCursor* menu) { ResetMenuRows(menu, screen->option_count); });
      } else {
        ShowPartDialog(screen, [&] { PickLevel(screen); });
      }
      screen->refresh = 1;
      PushHistory(screen, kLevelPage);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->unknown_9732 = 1;
    screen->refresh = 1;
    GoBackToPage(screen, screen->category == kBody ? kOpenBodyItems : kOpenItems);
  }
  MoveLevel(g, screen);
}


// TuningScreen::InputOptionRows (sub_821D60D0): a level's choices (state 7,
// the bonnet choice the row): a step picks it; A opens the bonnet's options
// (aero item 4's choice 1) or the pick's dialog; B goes back to the levels
// (aero item 4 also sets the stand's action 10).
void InputOptionRows(Guest& g, TuningScreen* screen) {
  constexpr int32_t kOpenLevels = 3;
  constexpr int32_t kOpenTypes = 4;
  constexpr int32_t kOpenOptions = 6;
  constexpr int32_t kAero = 4;
  constexpr int32_t kInterior = 6;
  constexpr uint8_t kOptionCount = 2;
  constexpr int32_t kStandBonnetAction = 10;
  ActionMapperEntry* mapper = PlayerMapper();
  MenuCursorUpdate(g, screen->category_menu);
  // unknown_9740[0]: the page's row.
  auto pick_row = [&] {
    const int32_t row = screen->category_menu->row;
    screen->unknown_9740[0] = uint32_t(row);
    screen->bonnet_choice = uint8_t(row);
  };
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    pick_row();
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    if (screen->category == kAero && screen->item == 4 && screen->bonnet_choice == 1) {
      screen->option_count = kOptionCount;
      screen->option = 0;
      screen->unknown_9712 = 1;
      screen->state = kOptionPage;
      pick_row();
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      ResetCommandQueue(screen->pages, kOptionPage);
      ResetMenuRows(screen->category_menu, screen->option_count);
      QueueCommands(screen->pages, kOpenOptions, -1, screen->state);
    } else {
      ShowPartDialog(screen, [] {});
    }
    screen->refresh = 1;
    PushHistory(screen, kChoicePage);
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    ResetMenuToPage(screen);
    const int32_t category = screen->category;
    if (category == 1 && screen->item == 3) {
      QueueCommands(screen->pages, kOpenLevels, -1, screen->state);
    } else if (category == kAero && screen->item == 4) {
      QueueCommands(screen->pages, kOpenTypes, -1, screen->state);
      screen->stand_action = kStandBonnetAction;
    } else if (category == kInterior && screen->item == 0) {
      QueueCommands(screen->pages, kOpenTypes, -1, screen->state);
    }
  }
  MoveOptionRow(g, screen);
}


// TuningScreen::InputTypes (sub_821D58E0): an item's types on the category
// menu (state 6): a step picks the type; X on exterior item 3 plays the
// type's sound; A on an available type opens its choices (aero item 4,
// interior item 0's types 1 to 4), the remove dialog (aero item 3's type 1
// with the sixth type, aero item 9's type 0) or the part's dialog; B goes back.
void InputTypes(Guest& g, TuningScreen* screen) {
  constexpr int32_t kAero = 4;
  constexpr int32_t kInterior = 6;
  constexpr int32_t kOpenLevels = 3;
  constexpr int32_t kOpenChoices = 5;
  constexpr int32_t kRemoveDialog = 14;
  constexpr int32_t kOpenRemoveDialog = 63;
  constexpr uint32_t kView = 157;
  constexpr uint32_t kFirstTypeSound = 16;  // Exterior item 3's types 0 to 3.
  ActionMapperEntry* mapper = PlayerMapper();
  // The pages whose types are a menu the player steps.
  const auto steps = [&] {
    const int32_t category = screen->category;
    const uint8_t item = screen->item;
    return (category == 0 && item == 2) || (category == kAero && item <= 9) ||
           (category == kCategoryExterior && item >= 2 && item <= 3) ||
           (category == kInterior && item <= 2);
  };
  // The menu's row picked as the type (unknown_9740[1] keeps the row).
  const auto pick_type = [&] {
    const int32_t row = screen->category_menu->row;
    screen->unknown_9740[1] = uint32_t(row);
    screen->type = uint8_t(row);
  };
  if (tuning_addons::ScrollsTypes(screen)) {
    MenuStepList(g, screen->category_menu);  // aero types past ten rows: the window's row in unknown_48
  } else if (steps()) {
    MenuCursorUpdate(g, screen->category_menu);
  }
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    PlayMenuSound(g, kSoundMove);
    const uint32_t list_row = screen->type_list_row;
    screen->refresh = 1;
    screen->previous_type_list_row = list_row;
    pick_type();
    screen->type_list_row = screen->category_menu->unknown_48;
  } else if (Pressed(g, mapper, kView)) {
    if (screen->category == kCategoryExterior && screen->item == 3 && screen->type <= 3) {
      PlayMenuSound(g, kFirstTypeSound + screen->type);
    }
  } else if (Pressed(g, mapper, kAccept)) {
    if (IsItemAvailable(screen, screen->type) == 0) {
      PlayMenuSound(g, kSoundRefused);
    } else {
      PlayMenuSound(g, kSoundAccept);
      const int32_t category = screen->category;
      const uint8_t item = screen->item;
      const uint8_t type = screen->type;
      const bool aero_choices = category == kAero && item == 4 && type != 0;
      const bool interior_choices = category == kInterior && item == 0 && type >= 1 && type <= 4;
      if (aero_choices || interior_choices) {
        screen->bonnet_choice = 0;
        pick_type();
        if (category == kAero && item == 4) {
          screen->row_count = 2;
        } else if (screen->type == 1 || screen->type == 2 || screen->type == 4) {
          screen->row_count = 4;
        } else if (screen->type == 3) {
          screen->row_count = 3;
        }
        screen->refresh = 1;
        screen->unknown_9716 = 1;
        screen->state = kChoicePage;
        ResetCommandQueue(screen->pages, kChoicePage);
        ResetMenuRows(screen->category_menu, screen->row_count);
        QueueCommands(screen->pages, kOpenChoices, -1, screen->state);
      } else if (category == kAero && ((item == 3 && screen->has_sixth_type == 1 && type == 1) ||
                                       (item == 9 && type == 0))) {
        screen->state = kRemoveDialog;
        screen->unknown_9672 = 0;
        ResetCommandQueue(screen->pages, kRemoveDialog);
        QueueCommands(screen->pages, kOpenRemoveDialog, -1, screen->state);
      } else {
        ShowPartDialog(screen, pick_type);
      }
      screen->refresh = 1;
      PushHistory(screen, kTypePage);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->unknown_9732 = 1;
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    const int32_t category = screen->category;
    const uint8_t item = screen->item;
    const auto back_to = [&](int32_t command) {
      ResetMenuToPage(screen);
      QueueCommands(screen->pages, command, -1, screen->state);
    };
    if (category == 0 && item == 2) {
      back_to(kOpenLevels);
    } else if (category == kAero) {
      back_to(kOpenItems);
      if (screen->item <= 4) {
        // The items' menu back at its place among the rows shown.
        screen->category_menu->unknown_48 = screen->unknown_25100;
        screen->category_menu->unknown_52 = screen->unknown_25104;
      }
    } else if ((category == kCategoryExterior && item >= 2 && item <= 3) ||
               (category == kInterior && item <= 2)) {
      back_to(kOpenItems);
    }
  }
  MoveType(g, screen);
}


namespace {

// The object at a guest address, address 0's included.
template <typename T>
T* HostAt(uint32_t address) {
  return reinterpret_cast<T*>(guest::Host(address));
}

// The stand model's record kept in the screen (TuningScreen::stand_record):
// ScenePools::GetB of the stage's model, then SceneModelRecord::Copy.
void KeepStandRecord(Guest& g, TuningScreen* screen) {
  constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.
  constexpr uint32_t kStageModelPool = 7;
  // Missing objects are address 0's, whose words the original reads.
  const auto* screens = HostAt<StandScreens>(*At<u32_be>(kStandScreens));
  const auto* holder = HostAt<GarageStageHolder>(screens->holder.address);
  const auto* stage = HostAt<GarageStage>(holder->stage.address);
  PoolNode* node = CarScenePoolObject(HostAt<CarScene>(*At<u32_be>(kCarScene)), kStageModelPool,
                                      stage->model_index);
  const auto* model = HostAt<SceneModel>(AddressOf(node));
  SceneModelRecordCopy(g, *reinterpret_cast<SceneModelRecord*>(screen->stand_record),
                       model->record);
}

// The category menu for a list longer than its rows shown, the cursor on
// `cursor` and the rows shown from the top.
void ResetScrolledMenu(MenuCursor* menu, uint32_t count, uint32_t cursor) {
  SetMenuPage(menu, count, cursor);
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->shoulders_step_rows = 0;
}

// The item page's constants and steps.
constexpr int32_t kItemPage = 4;

// The menu's row picked as the item (unknown_9740[0] keeps the row).
void PickItem(TuningScreen* screen) {
  const int32_t row = screen->category_menu->row;
  screen->unknown_9740[0] = uint32_t(row);
  screen->item = uint8_t(row);
}

// The item page goes on to `state` (the item page kept in the history), the
// queue reset to it.
void OpenItemPage(TuningScreen* screen, int32_t state) {
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  PushHistory(screen, kItemPage);
  screen->state = state;
  ResetCommandQueue(screen->pages, state);
}

// A on an available item: its levels, its types (aero items the car can't
// take refused), or its own page.
void AcceptItem(Guest& g, TuningScreen* screen) {
  constexpr int32_t kAero = 4;
  constexpr int32_t kInterior = 6;
  constexpr int32_t kWheelsPage = 15;
  constexpr int32_t kPaintPage = 18;
  constexpr int32_t kLightGroupsPage = 19;
  constexpr int32_t kEditorLoading = 60;
  constexpr int32_t kInteriorModesPage = 53;
  constexpr int32_t kOpenLevels = 3;
  constexpr int32_t kOpenTypes = 4;
  constexpr int32_t kOpenOptions = 6;
  constexpr int32_t kOpenWheels = 7;
  constexpr int32_t kOpenPaint = 10;
  constexpr int32_t kOpenLightGroups = 11;
  constexpr int32_t kOpenInteriorModes = 54;
  constexpr uint8_t kExteriorOptionCount = 2;
  constexpr int32_t kStandBonnetAction = 10;
  constexpr int32_t kVinylsMovie = 13;
  constexpr int32_t kStickersMovie = 14;
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  const bool has_levels = category == 0 || category == 1 || category == 3;
  const bool has_types = category == kAero ||
                         (category == kCategoryExterior && (item == 2 || item == 3)) ||
                         (category == kInterior && item <= 2);
  if (has_levels) {
    PlayMenuSound(g, kSoundAccept);
    screen->unknown_9740[0] = 0;
    screen->level = 0;
    screen->item = uint8_t(screen->category_menu->row);
    screen->level_count = uint8_t(TuningLevelCount(screen));
    OpenItemPage(screen, kLevelPage);
    if (tuning_addons::ScrollsLevels(screen)) {  // and a list of addon parts past ten rows
      ResetScrolledMenu(screen->category_menu, screen->level_count, screen->level);
      screen->unknown_25104 = 0;
      screen->unknown_25100 = 0;
    } else {
      ResetMenuRows(screen->category_menu, screen->level_count);
    }
    QueueCommands(screen->pages, kOpenLevels, -1, screen->state);
  } else if (has_types) {
    // aero_available by the item the cursor leaves.
    if (category == kAero && *Element<u32_be>(AddressOf(screen->aero_available), item) == 0) {
      PlayMenuSound(g, kSoundRefused);
      return;
    }
    PlayMenuSound(g, kSoundAccept);
    screen->type = 0;
    PickItem(screen);
    screen->type_count = uint8_t(TuningTypeCount(screen));
    OpenItemPage(screen, kTypePage);
    SetMenuPage(screen->category_menu, screen->type_count, screen->type);
    if (tuning_addons::ScrollsTypes(screen)) {
      // Aero types past ten rows (addon parts): a scrolled list, its window row type_list_row.
      ResetScrolledMenu(screen->category_menu, screen->type_count, screen->type);
      screen->type_list_row = 0;
      screen->previous_type_list_row = 0;
    }
    QueueCommands(screen->pages, kOpenTypes, -1, screen->state);
    if (screen->category == kAero && screen->item == 4) {
      screen->stand_action = kStandBonnetAction;
    }
  } else if (category == kCategoryExterior && item == 1) {
    PlayMenuSound(g, kSoundAccept);
    screen->option = 0;
    screen->option_count = kExteriorOptionCount;
    PickItem(screen);
    OpenItemPage(screen, kOptionPage);
    ResetMenuRows(screen->category_menu, screen->option_count);
    QueueCommands(screen->pages, kOpenOptions, -1, screen->state);
  } else if (category == kCategoryExterior && item == 0) {
    PlayMenuSound(g, kSoundAccept);
    screen->wheel_part = 0;
    PickItem(screen);
    OpenItemPage(screen, kWheelsPage);
    QueueCommands(screen->pages, kOpenWheels, -1, screen->state);
  } else if (category == kCategoryExterior && item == 4) {
    PlayMenuSound(g, kSoundAccept);
    // The paint page starts from the car's paint (the type also kept as the
    // type before).
    screen->paint_row = 0;
    screen->picked_hue = screen->paint_hue;
    screen->picked_saturation = screen->paint_saturation;
    screen->picked_value = screen->paint_value;
    screen->picked_paint_type = screen->paint_type;
    screen->unknown_30460[0] = 0;
    screen->unknown_30460[1] = 0;
    screen->unknown_30460[2] = uint32_t(int32_t(screen->paint_type));
    screen->unknown_30460[3] = 0;
    PickItem(screen);
    OpenItemPage(screen, kPaintPage);
    QueueCommands(screen->pages, kOpenPaint, -1, screen->state);
  } else if (category == kCategoryExterior && item == 5) {
    PlayMenuSound(g, kSoundAccept);
    screen->light_kit_group = 0;
    PickItem(screen);
    OpenItemPage(screen, kLightGroupsPage);
    QueueCommands(screen->pages, kOpenLightGroups, -1, screen->state);
  } else if (category == kCategoryExterior && (item == kItemVinyl || item == kItemStickers)) {
    // An editor: its movies reset, the car's choices stored, its layers
    // loaded, then the screen fades out while the images load (no history).
    PlayMenuSound(g, kSoundAccept);
    screen->editor_page = 0;
    PickItem(screen);
    SetEditorLimits(screen);
    screen->refresh = 1;
    screen->unknown_9716 = 1;
    const auto movie = [](int32_t id) {
      return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), id)));
    };
    ResetPose(g, movie(kVinylsMovie));
    ResetPose(g, movie(kStickersMovie));
    StoreToGarageCar(g, screen);
    if (screen->item == kItemVinyl) {
      LoadVinyls(g, screen);
      LoadPageLayouts(screen);
    } else {
      ResetStickerEditor(screen);
      LoadStickers(g, screen);
    }
    LoadDecalImages(g, screen);
    screen->state = kEditorLoading;
    ResetCommandQueue(screen->pages, kEditorLoading);
    ShowPage(screen->pages, screen->state);
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
  } else if (category == kInterior && item == 3) {
    PlayMenuSound(g, kSoundAccept);
    screen->interior_3_mode = 0;
    PickItem(screen);
    OpenItemPage(screen, kInteriorModesPage);
    QueueCommands(screen->pages, kOpenInteriorModes, -1, screen->state);
  }
}

}  // namespace

// TuningScreen::InputItems (sub_821DE148): a category's items on the category
// menu (state 4): a step picks the item; A keeps the stand model's record and,
// on an item the menu lets be picked, opens it (AcceptItem); B goes back.
void InputItems(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  constexpr int32_t kAero = 4;
  constexpr int32_t kOpenCategories = 0;
  ActionMapperEntry* mapper = PlayerMapper();
  if (screen->category == kAero) {
    MenuStepList(g, screen->category_menu);
  } else {
    MenuCursorUpdate(g, screen->category_menu);
  }
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    PickItem(screen);
    if (screen->category == kAero) {
      // The aero list's place among the rows shown, and the one before.
      screen->unknown_25104 = screen->unknown_25100;
      screen->unknown_25100 = screen->category_menu->unknown_48;
    }
  } else if (Pressed(g, mapper, kAccept)) {
    KeepStandRecord(g, screen);
    // unknown_9688[0]: the rows that can be picked, a bit each.
    if ((screen->unknown_9688[0] & base::Bit(screen->category_menu->row)) != 0) {
      AcceptItem(g, screen);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    ResetMenuToPage(screen);
    QueueCommands(screen->pages, kOpenCategories, -1, screen->state);
  }
  MoveItem(g, screen);
}

namespace {

// A wheel model brought into the brand's list of `count` models by one wrap at
// most (the game's adds wrap).
int32_t WrapModel(int32_t model, int32_t count) {
  if (model >= count) {
    return Offset(model, -count);
  }
  if (model < 0) {
    return Offset(model, count);
  }
  return model;
}

// The brand's models: its list's last index plus one.
int32_t ModelCount(const TuningScreen* screen) { return Offset(screen->wheel_last_model, 1); }

// The wheel model `step` rows from the current one.
int32_t ModelAt(const TuningScreen* screen, int32_t step) { return Offset(screen->wheel_model, step); }

// Wheel row node `node` (scene 1) shows the brand's model `model()`: its picture
// (kept within entries 0 to 206), its owned mark and the marks of the wheels on
// the car. The model is worked out again for each use, as the original does.
template <typename Model>
void FillPartRow(TuningScreen* screen, UiMovie* movie, int32_t node, Model model) {
  MovieNode* row = FindNode(movie, 1, node);
  MovieNode* owned_mark = ChildNode(row, 1);
  auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(row, 2));
  picture->texture_entry = uint32_t(tuning_addons::PictureNumber(WheelNumber(screen->wheel_brand, model())) - 1);
  owned_mark->visible =
      tuning_addons::Owned(screen, uint32_t(int32_t(screen->wheel_brand)), uint32_t(model())) != 0 ? 1 : 0;
  ShowPartMarks(screen, row, uint32_t(screen->wheel_brand), model());
  if (int32_t(picture->texture_entry) > 206) {
    picture->texture_entry = 206;
  } else if (int32_t(picture->texture_entry) < 0) {
    picture->texture_entry = 0;
  }
}

}  // namespace

// TuningScreen::FillPartRowsLeft (sub_821F2A88): the wheel page's rows (nodes 14
// to 19) refilled after a step left: a brand of two models shows the current
// and the next on rows 15 and 16; of three, the models from one before on rows
// 14 to 17; of five or more, from one before on rows 14 to 19 (wrapping). Four
// models (only with addon wheels) as five; the original drew nothing.
void FillPartRowsLeft(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = TuningMovie();
  const int32_t last = screen->wheel_last_model;
  if (last == 1) {
    HidePartMarks(g, screen);
    FillPartRow(screen, movie, 15, [&] { return ModelAt(screen, 0); });
    FillPartRow(screen, movie, 16, [&] { return ModelAt(screen, 1); });
  } else if (last == 2) {
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 4; r++) {
      FillPartRow(screen, movie, 14 + r, [&] { return WrapModel(ModelAt(screen, r - 1), 3); });
    }
  } else if (last >= 3) {  // four models: only with addon wheels
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 6; r++) {
      FillPartRow(screen, movie, 14 + r,
                  [&] { return WrapModel(ModelAt(screen, r - 1), ModelCount(screen)); });
    }
  }
}

// TuningScreen::FillPartRowsRight (sub_821F23D8): the same after a step right:
// two models show the one before and the current on rows 14 and 15; three, the
// models from one before on rows 14 to 16 and the next again on row 19; five or
// more, from one before on rows 14 to 19 (wrapping). Four models (only with
// addon wheels) as five; the original drew nothing.
void FillPartRowsRight(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = TuningMovie();
  const int32_t last = screen->wheel_last_model;
  if (last == 1) {
    HidePartMarks(g, screen);
    FillPartRow(screen, movie, 14, [&] { return ModelAt(screen, -1); });
    FillPartRow(screen, movie, 15, [&] { return ModelAt(screen, 0); });
  } else if (last == 2) {
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 3; r++) {
      FillPartRow(screen, movie, 14 + r, [&] { return WrapModel(ModelAt(screen, r - 1), 3); });
    }
    FillPartRow(screen, movie, 19, [&] { return WrapModel(ModelAt(screen, 1), 3); });
  } else if (last >= 3) {  // four models: only with addon wheels
    HidePartMarks(g, screen);
    for (int32_t r = 0; r < 6; r++) {
      FillPartRow(screen, movie, 14 + r,
                  [&] { return WrapModel(ModelAt(screen, r - 1), ModelCount(screen)); });
    }
  }
}

namespace {

// The wheel page's animations in movie 2: the brand list's rows (20 + the
// row), its up and down arrows, the model list's arrows (two models: their own).
constexpr int32_t kBrandRows = 20;
constexpr int32_t kBrandUpArrow = 30;
constexpr int32_t kBrandDownArrow = 31;
constexpr int32_t kModelRightArrow = 58;
constexpr int32_t kModelLeftArrow = 59;
constexpr int32_t kTwoModelsRightArrow = 63;
constexpr int32_t kTwoModelsLeftArrow = 64;

// A step to the next or the previous model: its name, then the arrow (a brand
// of one model has none; of two, only while the page refreshes) and the rows.
template <typename FillRows>
void AnimateModelStep(Guest& g, UiMovie* movie, TuningScreen* screen, int32_t arrow,
                      int32_t two_models_arrow, FillRows fill_rows) {
  SetPartName(g, screen);
  const int32_t last = screen->wheel_last_model;
  if (last != 0) {
    if (last != 1) {
      Replay(g, movie, arrow, 1);
    } else if (screen->refresh != 0) {
      Replay(g, movie, two_models_arrow, 1);
    }
  }
  fill_rows(g, screen);
}

// A step to the next or the previous brand: the arrow (a step that wrapped
// scrolls the list node back to the row instead; while the page refreshes and
// it didn't wrap: nothing), the brand's name, tab and rows, then the brand
// left stopped and the current one played and looped.
void AnimateBrandStep(Guest& g, UiMovie* movie, TuningScreen* screen, bool down) {
  const int32_t row = screen->brand_list_offset;  // The cursor's row in the brand list.
  const bool wrapped = down ? row == 0 && screen->unknown_25216 == 3  // The row before.
                            : row == 3 && screen->unknown_25216 == 0;
  if (screen->refresh == 0) {
    Replay(g, movie, down ? kBrandDownArrow : kBrandUpArrow, 1);
  } else if (wrapped) {
    UiMovieFinishNamed(g, movie, kBrandUpArrow);
    UiMovieFinishNamed(g, movie, kBrandDownArrow);
    MovieNode* list = ChildNode(FindNode(movie, 1, 9), 0);
    list->y = float(int32_t(uint32_t(int32_t(screen->brand_list_offset)) * 40));
  }
  SetPartName(g, screen);
  PlayGroupAnimation(g, screen);
  FillPartRows(g, screen);
  UiMovieFinishNamed(g, movie, Offset(screen->unknown_25216, kBrandRows));
  UiMovieFinishNamed(g, movie, Offset(screen->brand_list_offset, kBrandRows));
  UiMoviePlayNamed(g, movie, Offset(screen->brand_list_offset, kBrandRows), 1, 0, 0, 0);
  UiMovieMoveNamedAnimation(movie, Offset(screen->brand_list_offset, kBrandRows), true);  // LoopNamed
}

// The wheel page's animations stopped when it closes.
void FinishWheelPage(Guest& g, UiMovie* movie, const TuningScreen* screen) {
  UiMovieFinishNamed(g, movie, Offset(screen->brand_list_offset, kBrandRows));
  for (int32_t named : {kBrandUpArrow, kBrandDownArrow, kModelRightArrow, kModelLeftArrow, 70, 69}) {
    UiMovieFinishNamed(g, movie, named);
  }
}

}  // namespace

// TuningScreen::AnimateWheels (sub_821F4400): the wheel page's movie step after
// its input: left and right step the brand's models, up and down the brands, A
// and B stop the page's animations (B also plays the part page's return: 415
// plus the part, 1008 and 1012).
void AnimateWheels(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  ActionMapperEntry* mapper = PlayerMapper();
  UiMovie* movie = TuningMovie();
  if (Fired(g, mapper, kLeft, kLeftAlt)) {
    AnimateModelStep(g, movie, screen, kModelLeftArrow, kTwoModelsLeftArrow, FillPartRowsLeft);
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    AnimateModelStep(g, movie, screen, kModelRightArrow, kTwoModelsRightArrow, FillPartRowsRight);
  } else if (Fired(g, mapper, kUp, kUpAlt)) {
    AnimateBrandStep(g, movie, screen, false);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    AnimateBrandStep(g, movie, screen, true);
  } else if (Pressed(g, mapper, kAccept)) {
    FinishWheelPage(g, movie, screen);
  } else if (Pressed(g, mapper, kBack)) {
    FinishWheelPage(g, movie, screen);
    Replay(g, movie, Offset(screen->wheel_part, 415), 1);
    Replay(g, movie, 1008, 1);
    Replay(g, movie, 1012, 0);
  }
}

namespace {

// The last brand: 16, or the last addon brand (game/tuning_addons.h).
int32_t LastBrand() { return int32_t(tuning_addons::BrandCount()) - 1; }
constexpr int32_t kLastBrandRow = 3;  // The brand list shows four rows.

// A step to the next model (wrapping to the first; a brand of two models
// stops at the second and, past it, makes no sound and stops the refresh).
void NextModel(Guest& g, TuningScreen* screen) {
  const int32_t last = screen->wheel_last_model;
  if (last == 0) {
    return;
  }
  if (last == 1) {
    screen->wheel_model = Offset(screen->wheel_model, 1);
    if (screen->wheel_model <= 1) {
      PlayMenuSound(g, kSoundMove);
      screen->refresh = 1;
    } else {
      screen->refresh = 0;
      screen->wheel_model = 1;
    }
    return;
  }
  PlayMenuSound(g, kSoundMove);
  screen->wheel_model = Offset(screen->wheel_model, 1);
  if (last < screen->wheel_model) {
    screen->wheel_model = 0;
  }
}

// A step to the previous model (wrapping to the last; two models: as above).
void PreviousModel(Guest& g, TuningScreen* screen) {
  const int32_t last = screen->wheel_last_model;
  if (last == 0) {
    return;
  }
  if (last == 1) {
    screen->wheel_model = Offset(screen->wheel_model, -1);
    if (screen->wheel_model >= 0) {
      PlayMenuSound(g, kSoundMove);
      screen->refresh = 1;
    } else {
      screen->refresh = 0;
      screen->wheel_model = 0;
    }
    return;
  }
  PlayMenuSound(g, kSoundMove);
  screen->wheel_model = Offset(screen->wheel_model, -1);
  if (screen->wheel_model < 0) {
    screen->wheel_model = screen->wheel_last_model;
  }
}

// A step to the next or the previous brand, its first model: the list's row
// follows within the four rows shown; past either end of the brands both
// wrap. The page refreshes when the list scrolls or wraps.
void StepBrand(Guest& g, TuningScreen* screen, bool down) {
  PlayMenuSound(g, kSoundMove);
  const int32_t row = screen->brand_list_offset;
  const int32_t brand = screen->wheel_brand;
  const int32_t step = down ? 1 : -1;
  screen->unknown_25216 = uint32_t(row);    // The row before.
  screen->wheel_model = 0;
  screen->unknown_25208 = uint32_t(brand);  // The brand before.
  screen->brand_list_offset = Offset(row, step);
  screen->wheel_brand = Offset(brand, step);
  if (down ? screen->wheel_brand > LastBrand() : screen->wheel_brand < 0) {
    screen->wheel_brand = down ? 0 : LastBrand();
    screen->brand_list_offset = down ? 0 : kLastBrandRow;
    screen->refresh = 1;
  } else if (down ? screen->brand_list_offset > kLastBrandRow : screen->brand_list_offset < 0) {
    screen->brand_list_offset = down ? kLastBrandRow : 0;
    screen->refresh = 1;
  }
}

}  // namespace

// TuningScreen::InputWheels (sub_821F49A8): the wheel page (state 16): left
// and right step the brand's models, up and down the brands; A opens the
// stock wheels' paint (brand 0) or the inch-up page, B goes back to the wheel
// parts. The price panel (node 19) then shows the wheel's price and the brand's
// logo (node 17) shows for a brand past the stock wheels.
void InputWheels(Guest& g, TuningScreen* screen) {
  constexpr int32_t kWheels = 16;
  constexpr int32_t kStockPaint = 11;
  constexpr int32_t kInches = 17;
  constexpr int32_t kOpenStockPaint = 63;
  constexpr int32_t kOpenInches = 9;
  constexpr int32_t kOpenWheelParts = 7;
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = TuningMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kLeft, kLeftAlt)) {
    PreviousModel(g, screen);
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    NextModel(g, screen);
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
  } else if (const bool up = Fired(g, mapper, kUp, kUpAlt); up || Fired(g, mapper, kDown, kDownAlt)) {
    StepBrand(g, screen, !up);
    SetWheelListEnd(screen);
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
    ShowPricePanel(g, screen);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    if (screen->wheel_brand == 0) {
      screen->dialog_cursor = 0;
      PushHistory(screen, kWheels);
      screen->state = kStockPaint;
      ResetCommandQueue(screen->pages, kStockPaint);
      ResetMenuRows(screen->category_menu, 2);
      QueueCommands(screen->pages, kOpenStockPaint, -1, screen->state);
    } else {
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      // unknown_25232[0]: the inch page's last row.
      screen->unknown_25232[0] =
          hooks::CutCarWheels_MaxInchUp(g, AddressOf(screen));  // WheelShop::MaxInchUp
      screen->picked_inch_up = 0;
      GoForward(screen, kWheels, kInches, kOpenInches);
    }
    game::PreviewWheels(g, screen);  // TuningScreen::PreviewWheels
    ShowPricePanel(g, screen);
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->unknown_25232[2] = 1;
    screen->unknown_9732 = 1;
    screen->refresh = 1;
    GoBack(screen, kOpenWheelParts);
  }
  SetText(g, movie, 19, 4, 528);
  SetText(g, movie, 19, 2, 9, uint32_t(GetPrice(screen)));
  SetText(g, movie, 19, 3, 436);
  if (screen->wheel_brand == 0) {
    Hide(g, movie, -1, 17);
  } else {
    Show(g, movie, -1, 17);
    SetBrandLogo(screen);
  }
  AnimateWheels(g, screen);
}

namespace {

constexpr int32_t kLightKind0 = 21;  // The light kit's kind 0 page (state).

// Light kit kind 0's page (scene 23): rows 0 to 2 the color's three values
// (their marks 304 to 306), row 3 the choice (307, the choice's own 294 plus
// it) and row 4 a second choice (219 plus it). light_kit_a[3] is row 3's
// choice; unknown_30528[0] row 4's, [1] the row before, [2] and [3] rows 3's
// and 4's choices before.
constexpr int32_t kKind0RowMarks = 304;
constexpr int32_t kKind0Choices = 294;
constexpr int32_t kKind0SecondChoices = 219;

// The node's child `a`'s child `b`.
MovieNode* GrandChild(MovieNode* node, uint32_t a, uint32_t b) {
  return ChildNode(ChildNode(node, a), b);
}

// Replayed and looped.
void ReplayLooped(Guest& g, UiMovie* movie, int32_t named) {
  Replay(g, movie, named, 1);
  UiMovieMoveNamedAnimation(movie, named, true);  // LoopNamed
}

}  // namespace

// TuningScreen::AnimateLightKind0 (sub_821E8DA0): kind 0's page after its
// input: left and right move the three values' knobs (child 6 of nodes 2 to
// 4) to their values; A and B stop row 4's first two choices (when not on this
// page). While the page refreshes, the row left is stopped and the current one
// played; then the bars are set.
void AnimateLightKind0(Guest& g, TuningScreen* screen) {
  const float kKnobWidth = *At<f32_be>(0x8200B4EC);  // 480
  const float kPerStep = *At<f32_be>(0x820021BC);    // 1/360
  ActionMapperEntry* mapper = PlayerMapper();
  UiMovie* movie = TuningMovie();
  if (Fired(g, mapper, kLeft, kLeftAlt) || Fired(g, mapper, kRight, kRightAlt)) {
    for (int32_t k = 0; k < 3; k++) {
      MovieNode* knob = ChildNode(FindNode(movie, 23, 2 + k), 6);
      knob->x = float(int32_t(screen->light_kit_a[k])) * kKnobWidth * kPerStep;
    }
  } else if (Pressed(g, mapper, kAccept) || Pressed(g, mapper, kBack)) {
    if (screen->state != kLightKind0) {
      for (int32_t k = 0; k < 2; k++) {
        UiMovieFinishNamed(g, movie, kKind0SecondChoices + k);
      }
    }
  }
  if (screen->refresh == 1 && screen->state == kLightKind0) {
    switch (uint32_t(screen->unknown_30528[1])) {
      case 0:
      case 1:
      case 2:
        UiMovieFinishNamed(g, movie, kKind0RowMarks + int32_t(screen->unknown_30528[1]));
        break;
      case 3:
        UiMovieFinishNamed(g, movie, kKind0RowMarks + 3);
        UiMovieFinishNamed(g, movie, Offset(screen->unknown_30528[2], kKind0Choices));
        break;
      case 4:
        UiMovieFinishNamed(g, movie, Offset(screen->unknown_30528[3], kKind0SecondChoices));
        break;
    }
    const uint32_t row = uint32_t(screen->light_kit_a_row);
    if (row <= 3) {
      ChildNode(FindNode(movie, 23, 1), 1)->alpha = 0.0f;
      ReplayLooped(g, movie, kKind0RowMarks + int32_t(row));
      if (row == 3) {
        ReplayLooped(g, movie, Offset(screen->light_kit_a[3], kKind0Choices));
      }
    } else if (row == 4) {
      // Row 4: node 1's mark shown, the other rows' marks hidden and row 3's
      // choice dimmed.
      ChildNode(FindNode(movie, 23, 1), 1)->alpha = 1.0f;
      for (int32_t node = 2; node <= 4; node++) {
        GrandChild(FindNode(movie, 23, node), 4, 1)->alpha = 0.0f;
      }
      MovieNode* choices = FindNode(movie, 23, 5);
      GrandChild(choices, 3, 0)->alpha = 0.0f;
      GrandChild(choices, uint32_t(Offset(screen->light_kit_a[3], 4)), 3)->alpha = 0.7f;
      ReplayLooped(g, movie, Offset(screen->unknown_30528[0], kKind0SecondChoices));
    }
  }
  SetLightKind0Bars(screen);
}

namespace {

constexpr int32_t kLightKind1 = 22;  // The light kit's kind 1 page (state).

// Light kit kind 1's page (scene 24): row 0 the choice (its arrows 382 and
// 383, its number on nodes 14 and 17), row 1 the value (one bar), row 2 a
// choice (366 plus it) and row 3 a second choice (309 plus it); their marks
// 384 to 386. light_kit_b[0] is row 0's choice, [2] row 2's; unknown_30560[0]
// row 3's choice, [1] the row before, [2] row 0's choice before (node 17
// shows it), [3] and [4] rows 2's and 3's choices before.
constexpr int32_t kKind1RowMarks = 384;
constexpr int32_t kKind1Choices = 366;
constexpr int32_t kKind1SecondChoices = 309;

}  // namespace

// TuningScreen::AnimateLightKind1 (sub_821E97A8): kind 1's page after its
// input: left and right move the value's knob (node 3's child 6) and, on row
// 0, show the choice's numbers and play the arrow; A and B stop row 3's first
// two choices (when not on this page). While the page refreshes, the row left
// is stopped and the current one played; then the bar is set.
void AnimateLightKind1(Guest& g, TuningScreen* screen) {
  const float kKnobWidth = *At<f32_be>(0x8200B4EC);  // 480
  const float kPerStep = *At<f32_be>(0x820021BC);    // 1/360
  constexpr uint32_t kNumberString = 451;
  ActionMapperEntry* mapper = PlayerMapper();
  UiMovie* movie = TuningMovie();
  if (Fired(g, mapper, kLeft, kLeftAlt) || Fired(g, mapper, kRight, kRightAlt)) {
    MovieNode* knob = ChildNode(FindNode(movie, 24, 3), 6);
    knob->x = float(int32_t(screen->light_kit_b[1])) * kKnobWidth * kPerStep;
    if (screen->light_kit_b_row == 0) {
      UiMovieSetNodeText(g, movie, FindNode(movie, 24, 14), kNumberString,
             Offset(screen->light_kit_b[0], 1));  // UiMovie::SetNodeText
      UiMovieSetNodeText(g, movie, FindNode(movie, 24, 17), kNumberString,
             Offset(int32_t(screen->unknown_30560[2]), 1));  // UiMovie::SetNodeText
      if (Fired(g, mapper, kLeft, kLeftAlt)) {
        Replay(g, movie, 383, 1);
      } else if (Fired(g, mapper, kRight, kRightAlt)) {
        Replay(g, movie, 382, 1);
      }
    }
  } else if (Pressed(g, mapper, kAccept) || Pressed(g, mapper, kBack)) {
    if (screen->state != kLightKind1) {
      for (int32_t k = 0; k < 2; k++) {
        UiMovieFinishNamed(g, movie, kKind1SecondChoices + k);
      }
    }
  }
  if (screen->refresh == 1 && screen->state == kLightKind1) {
    switch (screen->unknown_30560[1]) {
      case 0:
      case 1:
        UiMovieFinishNamed(g, movie, kKind1RowMarks + int32_t(screen->unknown_30560[1]));
        break;
      case 2:
        UiMovieFinishNamed(g, movie, kKind1RowMarks + 2);
        UiMovieFinishNamed(g, movie, Offset(screen->unknown_30560[3], kKind1Choices));
        break;
      case 3:
        UiMovieFinishNamed(g, movie, Offset(screen->unknown_30560[4], kKind1SecondChoices));
        break;
    }
    const uint32_t row = uint32_t(screen->light_kit_b_row);
    if (row <= 2) {
      ChildNode(FindNode(movie, 24, 1), 1)->alpha = 0.0f;
      ReplayLooped(g, movie, kKind1RowMarks + int32_t(row));
      if (row == 2) {
        ReplayLooped(g, movie, Offset(screen->light_kit_b[2], kKind1Choices));
      }
    } else if (row == 3) {
      // Row 3: node 1's mark shown, the other rows' marks hidden and row 2's
      // choice dimmed.
      ChildNode(FindNode(movie, 24, 1), 1)->alpha = 1.0f;
      ChildNode(FindNode(movie, 24, 8), 0)->alpha = 0.0f;
      for (int32_t node : {15, 18, 5}) {
        FindNode(movie, 24, node)->alpha = 0.0f;
      }
      GrandChild(FindNode(movie, 24, 3), 4, 1)->alpha = 0.0f;
      MovieNode* choices = FindNode(movie, 24, 4);
      GrandChild(choices, 3, 0)->alpha = 0.0f;
      GrandChild(choices, uint32_t(Offset(screen->light_kit_b[2], 4)), 3)->alpha = 0.7f;
      ReplayLooped(g, movie, Offset(screen->unknown_30560[0], kKind1SecondChoices));
    }
  }
  SetLightKind1Bar(screen);
}

namespace {

// `action`'s analog value (0 to 1).
double HeldTime(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  g.CallVirtual(entry->mapper.get(), ActionMapperSlots::kAnalogValue, action);
  return g.ctx.f1.f64;
}

// A held value's step: 1, 2 when pressed past 0.66 and 5 past 0.83 (the
// analog value asked again for each test; a blocked mapper steps 1).
int32_t HeldStep(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  const double kFaster = float(*At<f32_be>(0x82002C80));   // 0.66
  const double kFastest = float(*At<f32_be>(0x82002BF4));  // 0.83
  if (entry->disabled == 1 || HeldTime(g, entry, action) < kFaster) {
    return 1;
  }
  if (entry->disabled == 1 || HeldTime(g, entry, action) < kFastest) {
    return 2;
  }
  return 5;
}

// A row or choice step that moved: the sound, and the page refreshes.
void Moved(Guest& g, TuningScreen* screen) {
  PlayMenuSound(g, kSoundMove);
  screen->refresh = 1;
}

constexpr int32_t kMaxLightValue = 360;

// A light kit kind's page or the paint page: its rows, its choice row's choice
// (0 to `last_choice`) and its last row's (0 or 1), each kept as it was for the
// page's movie step.
struct ColorPage {
  int32_t state;
  i32_be& row;
  int32_t last_row;
  i32_be& choice;
  int32_t last_choice;
  u32_be& second_choice;
  u32_be& row_before;
  u32_be& choice_before;
  u32_be& second_choice_before;
  u32_be* opened_first = nullptr;  // Set when A opens the first choice's page, cleared for the second's.
};

ColorPage Kind0Page(TuningScreen* screen) {
  return {kLightKind0,           screen->light_kit_a_row, 4,
          screen->light_kit_a[3], 7, screen->unknown_30528[0], screen->unknown_30528[1],
          screen->unknown_30528[2], screen->unknown_30528[3]};
}

ColorPage Kind1Page(TuningScreen* screen) {
  return {kLightKind1,           screen->light_kit_b_row, 3,
          screen->light_kit_b[2], 7, screen->unknown_30560[0], screen->unknown_30560[1],
          screen->unknown_30560[3], screen->unknown_30560[4]};
}

// Up or down: the row steps (no wrap; at an end, no sound).
void StepColorRow(Guest& g, TuningScreen* screen, const ColorPage& page, bool down) {
  page.choice_before = uint32_t(int32_t(page.choice));
  page.second_choice_before = page.second_choice;
  const int32_t row = page.row;
  page.row_before = uint32_t(row);
  page.row = Offset(row, down ? 1 : -1);
  if (down ? page.row <= page.last_row : page.row >= 0) {
    Moved(g, screen);
  } else {
    page.row = down ? page.last_row : 0;
  }
}

// The cursor to the last row with `choice`.
void ToSecondChoice(TuningScreen* screen, const ColorPage& page, uint32_t choice) {
  page.row_before = uint32_t(int32_t(page.row));
  const uint32_t before = page.second_choice;
  page.choice_before = uint32_t(int32_t(page.choice));
  screen->refresh = 1;
  page.second_choice = choice;
  page.second_choice_before = before;
  page.row = page.last_row;
}

// Left or right on the choice row (0 to 7) or the last row (0 or 1).
void StepColorChoice(Guest& g, TuningScreen* screen, const ColorPage& page, bool right) {
  if (page.row != page.last_row) {
    page.choice_before = uint32_t(int32_t(page.choice));
    page.choice = Offset(page.choice, right ? 1 : -1);
    if (right ? page.choice <= page.last_choice : page.choice >= 0) {
      Moved(g, screen);
    } else {
      page.choice = right ? page.last_choice : 0;
    }
  } else {
    page.second_choice_before = page.second_choice;
    const int32_t choice = Offset(int32_t(page.second_choice), right ? 1 : -1);
    page.second_choice = uint32_t(choice);
    if (right ? choice <= 1 : choice >= 0) {
      Moved(g, screen);
    } else {
      page.second_choice = right ? 1 : 0;
    }
  }
}

// Left or right on a value row: the value steps by the time held (0 to `max`;
// the light kits' pages also refresh).
void StepColorValue(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper, i32_be& value,
                    bool right, int32_t max = kMaxLightValue, bool refresh = true) {
  if (refresh) {
    screen->refresh = 1;
  }
  const int32_t step = HeldStep(g, mapper, right ? kRightAlt : kLeftAlt);
  value = Offset(value, right ? step : -step);
  if (right ? value > max : value < 0) {
    value = right ? max : 0;
  } else {
    PlayMenuSound(g, kSoundMove);
  }
}

// A light kit kind's page or the paint page: up and down pick the row, left
// and right step it (`step_row`: the page's own rows); A on the last row opens
// its choice's page (12 or 13; elsewhere it goes to the last row's first
// choice), B goes to the last row's second choice (B there does nothing).
template <typename StepRow>
void InputColorPage(Guest& g, TuningScreen* screen, const ColorPage& page, StepRow step_row) {
  constexpr int32_t kChoicePages[2] = {12, 13};
  constexpr int32_t kOpenChoicePage = 63;
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    StepColorRow(g, screen, page, false);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    StepColorRow(g, screen, page, true);
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    step_row(mapper, false);
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    step_row(mapper, true);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    const uint32_t choice = page.second_choice;
    if (page.row == page.last_row && choice <= 1) {
      screen->unknown_9666[1 + choice] = 0;  // The choice page's cursor.
      screen->refresh = 1;
      GoForward(screen, page.state, kChoicePages[choice], kOpenChoicePage);
      if (page.opened_first != nullptr) {
        *page.opened_first = choice == 0 ? 1 : 0;
      }
    } else {
      ToSecondChoice(screen, page, 0);
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    if (page.row != page.last_row || page.second_choice != 1) {
      ToSecondChoice(screen, page, 1);
    }
  }
}

}  // namespace

// TuningScreen::InputLightKind0 (sub_821EDDC8): light kit kind 0's page (state
// 21, rows 0 to 4): rows 0 to 2 step the color's values, row 3 the choice.
void InputLightKind0(Guest& g, TuningScreen* screen) {
  const ColorPage page = Kind0Page(screen);
  InputColorPage(g, screen, page, [&](ActionMapperEntry* mapper, bool right) {
    const uint32_t row = uint32_t(int32_t(page.row));
    page.row_before = row;
    if (row <= 2) {
      StepColorValue(g, screen, mapper, screen->light_kit_a[row], right);
    } else if (row <= 4) {
      StepColorChoice(g, screen, page, right);
    }
  });
  AnimateLightKind0(g, screen);
}

// TuningScreen::InputLightKind1 (sub_821EE668): light kit kind 1's page (state
// 22, rows 0 to 3): row 0 steps the kind's choice (0 to 7; 0 to 9 for group 1;
// wrapping), row 1 the value, row 2 the choice.
void InputLightKind1(Guest& g, TuningScreen* screen) {
  const ColorPage page = Kind1Page(screen);
  InputColorPage(g, screen, page, [&](ActionMapperEntry* mapper, bool right) {
    const uint32_t row = uint32_t(int32_t(page.row));
    page.row_before = row;
    if (row == 0) {
      if (right) {
        PlayMenuSound(g, kSoundMove);
      }
      const int32_t last = screen->light_kit_group == 1 ? 9 : 7;
      screen->refresh = 1;
      if (!right) {
        PlayMenuSound(g, kSoundMove);
      }
      i32_be& kind = screen->light_kit_b[0];
      screen->unknown_30560[2] = uint32_t(int32_t(kind));  // Row 0's choice before.
      kind = Offset(kind, right ? 1 : -1);
      if (right ? kind > last : kind < 0) {
        kind = right ? 0 : last;
      }
    } else if (row == 1) {
      StepColorValue(g, screen, mapper, screen->light_kit_b[1], right);
    } else if (row <= 3) {
      StepColorChoice(g, screen, page, right);
    }
  });
  AnimateLightKind1(g, screen);
}

namespace {

// The paint page's (scene 21) rows' marks: 212 to 214 the hue, saturation and
// value, 215 or 216 the type row by the type, 178 or 179 the last row by its
// choice. unknown_30460[0] is the last row's choice, [1] the row before, [2]
// the type before and [3] the last row's choice before.
constexpr int32_t kPaintRowMarks = 212;

int32_t PaintTypeMark(int32_t type) { return type == 0 ? 215 : 216; }
int32_t PaintLastRowMark(int32_t choice) { return choice == 0 ? 178 : 179; }

}  // namespace

// TuningScreen::AnimatePaint (sub_821F1D88): the paint page (state 18) after
// its input: left and right move the hue's, saturation's and value's knobs
// (child 10 of nodes 2 to 4); while the page refreshes, the row left is
// stopped and the current one played (on a still page A, then B, is only
// asked); then the three values' numbers and the gradients are set.
void AnimatePaint(Guest& g, TuningScreen* screen) {
  constexpr uint32_t kValueString = 8;
  guest::StackFrame frame(g.ctx, 144);
  const float kHueScale = *At<f32_be>(0x8200B4F4);    // 440/359
  const float kValueScale = *At<f32_be>(0x8200B4F0);  // 440/255
  ActionMapperEntry* mapper = PlayerMapper();
  UiMovie* movie = TuningMovie();
  if (Fired(g, mapper, kLeft, kLeftAlt) || Fired(g, mapper, kRight, kRightAlt)) {
    ChildNode(FindNode(movie, 21, 2), 10)->x = float(int32_t(screen->picked_hue)) * kHueScale;
    ChildNode(FindNode(movie, 21, 3), 10)->x =
        float(int32_t(screen->picked_saturation)) * kValueScale;
    ChildNode(FindNode(movie, 21, 4), 10)->x = float(int32_t(screen->picked_value)) * kValueScale;
  }
  if (screen->refresh != 0) {
    switch (screen->unknown_30460[1]) {
      case 0:
      case 1:
      case 2:
        UiMovieFinishNamed(g, movie, kPaintRowMarks + int32_t(screen->unknown_30460[1]));
        break;
      case 3:
        UiMovieFinishNamed(g, movie, PaintTypeMark(int32_t(screen->unknown_30460[2])));
        break;
      case 4:
        UiMovieFinishNamed(g, movie, PaintLastRowMark(int32_t(screen->unknown_30460[3])));
        break;
    }
    const uint32_t row = uint32_t(screen->paint_row);
    if (row <= 3) {
      ChildNode(FindNode(movie, 21, 1), 1)->alpha = 0.0f;
      ReplayLooped(g, movie, row == 3 ? PaintTypeMark(screen->picked_paint_type)
                                      : kPaintRowMarks + int32_t(row));
    } else if (row == 4) {
      // Row 4: node 1's mark shown, the other rows' marks hidden.
      ChildNode(FindNode(movie, 21, 1), 1)->alpha = 1.0f;
      for (int32_t node = 2; node <= 4; node++) {
        GrandChild(FindNode(movie, 21, node), 5, 1)->alpha = 0.0f;
      }
      MovieNode* types = FindNode(movie, 21, 5);
      GrandChild(types, 3, 0)->alpha = 0.0f;
      GrandChild(types, 4, 3)->visible = 0;
      GrandChild(types, 5, 3)->visible = 0;
      ReplayLooped(g, movie, PaintLastRowMark(int32_t(screen->unknown_30460[0])));
    }
  } else if (!Pressed(g, mapper, kAccept)) {
    Pressed(g, mapper, kBack);
  }
  for (int32_t k = 0; k < 3; k++) {
    UiMovieSetNodeText(g, movie, ChildNode(FindNode(movie, 21, 2 + k), 6), kValueString,
           int32_t(*Element<i32_be>(AddressOf(&screen->picked_hue), uint32_t(k))));  // UiMovie::SetNodeText
  }
  SetPaintGradients(g, screen);
}

// TuningScreen::InputPaint (sub_821F35A8): the paint page (state 18, rows 0 to
// 4): row 0 steps the hue by the time held (wrapping at 360), rows 1 and 2 the
// saturation and value (0 to 255), row 3 the type (0 or 1). A on the last row
// also sets unknown_36824 (1 for its first choice's page, 0 for the second's).
void InputPaint(Guest& g, TuningScreen* screen) {
  constexpr int32_t kPaint = 18;
  constexpr int32_t kMaxPaintValue = 255;
  const ColorPage page = {kPaint,
                          screen->paint_row,
                          4,
                          screen->picked_paint_type,
                          1,
                          screen->unknown_30460[0],
                          screen->unknown_30460[1],
                          screen->unknown_30460[2],
                          screen->unknown_30460[3],
                          &screen->unknown_36824};
  InputColorPage(g, screen, page, [&](ActionMapperEntry* mapper, bool right) {
    const uint32_t row = uint32_t(int32_t(page.row));
    page.row_before = row;
    if (row == 0) {
      PlayMenuSound(g, kSoundMove);
      const int32_t step = HeldStep(g, mapper, right ? kRightAlt : kLeftAlt);
      i32_be& hue = screen->picked_hue;
      hue = Offset(hue, right ? step : -step);
      if (right ? hue > 359 : hue < 0) {
        hue = Offset(hue, right ? -360 : 360);
      }
    } else if (row <= 2) {
      i32_be& value = row == 1 ? screen->picked_saturation : screen->picked_value;
      StepColorValue(g, screen, mapper, value, right, kMaxPaintValue, false);
    } else if (row <= 4) {
      StepColorChoice(g, screen, page, right);
    }
  });
  AnimatePaint(g, screen);
}

namespace {

// The interior grid's named animations in movie 2: grid row r's is 74 + r (the
// row below the grid, 4, is 79), the up and down arrows' 84 and 85, column c's
// cell 116 + 5c, the right arrow's 145 + c (150 for column 0), the left's
// 155 - c, the column cells' frame 145.
constexpr int32_t kGridRows = 74;
constexpr int32_t kGridUpArrow = 84;
constexpr int32_t kGridDownArrow = 85;
constexpr int32_t kGridCells = 116;
constexpr int32_t kGridColumns = 145;
constexpr int32_t kGridBelowRow = 79;
constexpr int32_t kGridLastRow = 77;  // Row 3's.
constexpr int32_t kGridClose = 1006;

int32_t GridCell(uint32_t column) { return kGridCells + 5 * int32_t(column); }

void Finish(Guest& g, UiMovie* movie, int32_t named) { UiMovieFinishNamed(g, movie, named); }

void Play(Guest& g, UiMovie* movie, int32_t named) { UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0); }

// `named` restarted and looped.
void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  Finish(g, movie, named);
  Play(g, movie, named);
  UiMovieMoveNamedAnimation(movie, named, true);
}

// The grid row's five cells: the owned mark (child 5) by the choice's flag,
// the picture (child 6) the row's entry.
void ShowGridRowMarks(TuningScreen* screen, UiMovie* movie) {
  for (int32_t k = 0; k < 5; k++) {
    MovieNode* cell = FindNode(movie, 2, 9 + k);
    ChildNode(cell, 5)->visible = GetChoiceFlag(screen, uint32_t(k)) != 0 ? 1 : 0;
    auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(cell, 6));
    picture->texture_entry = uint32_t(int32_t(screen->unknown_33564)) * 5 + uint32_t(k);
  }
}

// Every row and arrow stopped, and the column's cell (columns 0 to 4).
// Returns false when the column is past the grid.
bool FinishGrid(Guest& g, UiMovie* movie, const TuningScreen* screen) {
  for (int32_t k = 0; k < 10; k++) {
    Finish(g, movie, kGridRows + k);
  }
  Finish(g, movie, kGridUpArrow);
  Finish(g, movie, kGridUpArrow);
  Finish(g, movie, kGridDownArrow);
  Finish(g, movie, kGridDownArrow);
  const uint32_t column = screen->unknown_33572;
  if (column >= 5) {
    return false;
  }
  Finish(g, movie, GridCell(column));
  return true;
}

// A row step (refresh set): a wrapped step scrolls the grid's list (child 0 of
// scene 2's node 0) to its top or bottom; a step onto or off the row below the
// grid plays its arrow twice; the left row stopped and the new one looped.
// Steps onto a grid row from outside it show the row's marks.
void AnimateGridRowStep(Guest& g, UiMovie* movie, TuningScreen* screen, bool up) {
  const int32_t arrow = up ? kGridUpArrow : kGridDownArrow;
  if (screen->unknown_33568 != 0) {
    Finish(g, movie, kGridUpArrow);
    Finish(g, movie, kGridUpArrow);
    Finish(g, movie, kGridDownArrow);
    Finish(g, movie, kGridDownArrow);
    // 200.0 (0x8200275C) and 0.0 (0x82000A24).
    ChildNode(FindNode(movie, 2, 0), 0)->y = up ? 200.0f : 0.0f;
    Finish(g, movie, up ? kGridRows : kGridBelowRow);
    PlayLooped(g, movie, up ? kGridBelowRow : kGridRows);
    if (!up) {
      ShowGridRowMarks(screen, movie);
    }
    return;
  }
  const int32_t row = screen->unknown_33564;
  if (row == (up ? 3 : 4)) {
    Finish(g, movie, arrow);
    Finish(g, movie, arrow);
    Play(g, movie, arrow);
    Play(g, movie, arrow);
    Finish(g, movie, up ? kGridBelowRow : kGridLastRow);
    PlayLooped(g, movie, up ? kGridLastRow : kGridBelowRow);
    Finish(g, movie, kGridColumns);
    if (up) {
      ShowGridRowMarks(screen, movie);
    }
    return;
  }
  Finish(g, movie, arrow);
  Play(g, movie, arrow);
  Finish(g, movie, Offset(row, kGridRows + (up ? 1 : -1)));
  PlayLooped(g, movie, Offset(row, kGridRows));
  Finish(g, movie, kGridColumns);
  Play(g, movie, kGridColumns);
}

// A column step (refresh set): the arrow played, the left cell stopped and the
// new one looped.
void AnimateGridColumnStep(Guest& g, UiMovie* movie, const TuningScreen* screen, bool right) {
  const uint32_t column = screen->unknown_33572;
  const int32_t arrow = right ? (column == 0 ? 150 : kGridColumns + int32_t(column))
                              : (column == 4 ? 151 : 155 - int32_t(column));
  Finish(g, movie, arrow);
  Play(g, movie, arrow);
  if (column >= 5) {
    return;
  }
  Finish(g, movie, GridCell(right ? (column + 4) % 5 : (column + 1) % 5));
  PlayLooped(g, movie, GridCell(column));
}

}  // namespace

// TuningScreen::AnimateInteriorGrid (sub_821EB458): the interior grid page's
// movie after its input: the arrows' steps animate the rows and cells (only
// while refresh is set), A stops the grid, B stops it and plays its closing.
void AnimateInteriorGrid(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if (Fired(g, mapper, kUp, kUpAlt)) {
    if (screen->refresh != 0) {
      AnimateGridRowStep(g, movie, screen, true);
    }
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    if (screen->refresh != 0) {
      AnimateGridRowStep(g, movie, screen, false);
    }
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    if (screen->refresh != 0) {
      AnimateGridColumnStep(g, movie, screen, false);
    }
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    if (screen->refresh != 0) {
      AnimateGridColumnStep(g, movie, screen, true);
    }
  } else if (Pressed(g, mapper, kAccept)) {
    FinishGrid(g, movie, screen);
  } else if (Pressed(g, mapper, kBack)) {
    FinishGrid(g, movie, screen);
    Finish(g, movie, kGridClose);
    UiMoviePlayNamed(g, movie, kGridClose, 0, 0, 0, 0);
  }
}

// TuningScreen::InputInteriorGrid (sub_821EF450): the interior's 5 by 5 grid
// page (state 56; unknown_33564 the row, 4 the row below the grid,
// unknown_33572 the column, unknown_33568 set when a row step wrapped): the
// arrows step (wrapping; left and right do nothing on row 4), A opens the
// pick's dialog (on row 4: the slot page, 58), B goes back. While the
// rows' animation (145) stands at frame 6, the grid row's five cells show
// their numbers, owned marks and pictures.
void InputInteriorGrid(Guest& g, TuningScreen* screen) {
  constexpr int32_t kGrid = 56;
  constexpr int32_t kSlots = 58;
  constexpr int32_t kOpenSlots = 58;
  constexpr int32_t kBackCommand = 54;
  constexpr int32_t kLast = 4;
  constexpr uint32_t kNumberString = 380;
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = TuningMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  i32_be& grid_row = screen->unknown_33564;
  i32_be& column = screen->unknown_33572;
  auto step_row = [&](int32_t step) {
    PlayMenuSound(g, kSoundMove);
    screen->refresh = 1;
    const int32_t row = Offset(int32_t(grid_row), step);
    grid_row = row;
    if (step < 0 ? row < 0 : row > kLast) {
      grid_row = step < 0 ? kLast : 0;
      screen->unknown_33568 = 1;
    } else {
      screen->unknown_33568 = 0;
    }
  };
  auto step_column = [&](int32_t step) {
    if (grid_row != kLast) {
      PlayMenuSound(g, kSoundMove);
    }
    if (grid_row == kLast) {
      return;
    }
    screen->refresh = 1;
    const int32_t next = Offset(int32_t(column), step);
    column = next;
    if (step < 0 ? next < 0 : next > kLast) {
      column = step < 0 ? kLast : 0;
    }
  };
  if (Fired(g, mapper, kUp, kUpAlt)) {
    step_row(-1);
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    step_row(1);
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    step_column(-1);
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    step_column(1);
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, kSoundAccept);
    screen->refresh = 1;
    PushHistory(screen, kGrid);
    if (grid_row == kLast) {
      screen->unknown_9716 = 1;
      screen->state = kSlots;
      screen->unknown_33576[0] = 0;  // The slot.
      ResetCommandQueue(screen->pages, kSlots);
      QueueCommands(screen->pages, kOpenSlots, -1, screen->state);
    } else {
      ShowPartDialog(screen, [] {});
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, kSoundBack);
    screen->refresh = 1;
    GoBack(screen, kBackCommand);
  }
  g.ctx.f1.f64 = UiMovieNamedAnimationTime(movie, 145);  // UiMovie::NamedAnimationTime
  if (g.ctx.f1.f64 == double(*At<f32_be>(0x82002C90)) && grid_row != kLast) {  // 6
    for (int32_t k = 0; k < 5; k++) {
      MovieNode* cell = FindNode(movie, 2, 9 + k);
      UiMovieSetNodeText(g, movie, ChildNode(cell, 2), kNumberString, k + 1);
      ChildNode(cell, 5)->visible = GetChoiceFlag(screen, uint32_t(k)) != 0 ? 1 : 0;
      auto* picture = reinterpret_cast<MoviePicture*>(ChildNode(cell, 6));
      picture->texture_entry = uint32_t(grid_row) * 5 + uint32_t(k);
    }
  }
  AnimateInteriorGrid(g, screen);
}

}  // namespace game

using game::TuningScreen;
using guest::At;

#define SBX_TUNING_MENU_PAGE(address, body)                                \
  extern "C" GUEST_FUNC(sub_##address) {                                   \
    GUEST_FUNC_PROLOGUE();                                                 \
    guest::Guest g(ctx, base);                                             \
    [[maybe_unused]] TuningScreen* screen = At<TuningScreen>(ctx.r3.u32);  \
    body;                                                                  \
  }

// r3 the screen throughout.
SBX_TUNING_MENU_PAGE(821D82A8, game::ShowPricePanel(g, screen))  // ShowPricePanel
SBX_TUNING_MENU_PAGE(821E09B0, game::LeaveTuningScreen(g, screen, At<game::MessageDispatcher>(ctx.r4.u32)))  // Leave: r4 the dispatcher
SBX_TUNING_MENU_PAGE(821D6C00, game::BackToItems(g, screen))  // BackToItems
SBX_TUNING_MENU_PAGE(821D6AB0, game::LeaveEditor(g, screen))  // LeaveEditor
SBX_TUNING_MENU_PAGE(821D6938, game::EnterEditor(g, screen))  // EnterEditor
SBX_TUNING_MENU_PAGE(821DC5A0, game::SetAeroAvailability(g, screen))  // SetAeroAvailability
SBX_TUNING_MENU_PAGE(821CC4D0, ctx.r3.u64 = uint32_t(game::TestAndSetWheelFlag(screen, ctx.r4.s32)))  // TestAndSetWheelFlag: r4 the wheel
// r4 the RGBA out, r5 the HSV in (r3 unused).
SBX_TUNING_MENU_PAGE(821E6F28, game::HsvToRgb(At<guest::f32_be>(ctx.r4.u32), At<guest::f32_be>(ctx.r5.u32)))  // HsvToRgb
SBX_TUNING_MENU_PAGE(821E8638, game::SetLightKind0Bars(screen))  // SetLightKind0Bars
SBX_TUNING_MENU_PAGE(821E9370, game::SetLightKind1Bar(screen))  // SetLightKind1Bar
SBX_TUNING_MENU_PAGE(821E7990, game::SetPaintGradients(g, screen))  // SetPaintGradients
SBX_TUNING_MENU_PAGE(821ED670, game::InputLightGroups(g, screen))  // InputLightGroups
SBX_TUNING_MENU_PAGE(821D4F10, game::InputCategories(g, screen))  // InputCategories
SBX_TUNING_MENU_PAGE(821EC6E0, game::InputWheelParts(g, screen))  // InputWheelParts
SBX_TUNING_MENU_PAGE(821EFAA0, game::InputPickSlot(g, screen))  // InputPickSlot
SBX_TUNING_MENU_PAGE(821EFDD8, game::InputRemoveSlot(g, screen))  // InputRemoveSlot
SBX_TUNING_MENU_PAGE(821ED0E8, game::SetBrandLogo(screen))  // SetBrandLogo
SBX_TUNING_MENU_PAGE(821E7E28, game::AnimateLightGroups(g, screen))  // AnimateLightGroups
SBX_TUNING_MENU_PAGE(821E71E8, game::AnimateWheelParts(g, screen))  // AnimateWheelParts
SBX_TUNING_MENU_PAGE(821E7618, game::AnimateInches(g, screen))  // AnimateInches
SBX_TUNING_MENU_PAGE(821E82E0, game::AnimateLightKinds(g, screen))  // AnimateLightKinds
SBX_TUNING_MENU_PAGE(821CB368, ctx.r3.u64 = uint32_t(game::IsPickOwned(screen)))  // IsPickOwned
SBX_TUNING_MENU_PAGE(821D65A0, game::InputOptions(g, screen))  // InputOptions
SBX_TUNING_MENU_PAGE(821EECE8, game::InputInteriorList(g, screen))  // InputInteriorList
SBX_TUNING_MENU_PAGE(821CC708, game::MenuStepList(g, At<game::MenuCursor>(ctx.r3.u32)))  // Menu::StepList: r3 the cursor
SBX_TUNING_MENU_PAGE(821CB9D0, game::MarkOwned(screen))  // MarkOwned
SBX_TUNING_MENU_PAGE(821ED1F8, game::InputInches(g, screen))  // InputInches
SBX_TUNING_MENU_PAGE(821ED938, game::InputLightKinds(g, screen))  // InputLightKinds
SBX_TUNING_MENU_PAGE(821F15E8, game::PlaceInteriorMarks(screen))  // PlaceInteriorMarks
SBX_TUNING_MENU_PAGE(821E9F08, game::AnimateInteriorModes(g, screen))  // AnimateInteriorModes
SBX_TUNING_MENU_PAGE(821F3EB8, game::InputInteriorModes(g, screen))  // InputInteriorModes
SBX_TUNING_MENU_PAGE(821EA498, game::AnimateInteriorList(g, screen))  // AnimateInteriorList
SBX_TUNING_MENU_PAGE(821EAB78, game::AnimateInteriorOptions(g, screen))  // AnimateInteriorOptions
SBX_TUNING_MENU_PAGE(821EF058, game::InputInteriorOptions(g, screen))  // InputInteriorOptions
SBX_TUNING_MENU_PAGE(821EBFF8, game::AnimateSlots(g, screen))  // AnimateSlots
SBX_TUNING_MENU_PAGE(821E01B0, game::SetCurrentChoice(g, screen))  // SetCurrentChoice
SBX_TUNING_MENU_PAGE(821D5260, game::InputLevels(g, screen))  // InputLevels
SBX_TUNING_MENU_PAGE(821D60D0, game::InputOptionRows(g, screen))  // InputOptionRows
SBX_TUNING_MENU_PAGE(821D58E0, game::InputTypes(g, screen))  // InputTypes
SBX_TUNING_MENU_PAGE(821DE148, game::InputItems(g, screen))  // InputItems
SBX_TUNING_MENU_PAGE(821F2A88, game::FillPartRowsLeft(g, screen))  // FillPartRowsLeft
SBX_TUNING_MENU_PAGE(821F23D8, game::FillPartRowsRight(g, screen))  // FillPartRowsRight
SBX_TUNING_MENU_PAGE(821F4400, game::AnimateWheels(g, screen))  // AnimateWheels
SBX_TUNING_MENU_PAGE(821F49A8, game::InputWheels(g, screen))  // InputWheels
SBX_TUNING_MENU_PAGE(821E8DA0, game::AnimateLightKind0(g, screen))  // AnimateLightKind0
SBX_TUNING_MENU_PAGE(821EDDC8, game::InputLightKind0(g, screen))  // InputLightKind0
SBX_TUNING_MENU_PAGE(821E97A8, game::AnimateLightKind1(g, screen))  // AnimateLightKind1
SBX_TUNING_MENU_PAGE(821EE668, game::InputLightKind1(g, screen))  // InputLightKind1
SBX_TUNING_MENU_PAGE(821F1D88, game::AnimatePaint(g, screen))  // AnimatePaint
SBX_TUNING_MENU_PAGE(821F35A8, game::InputPaint(g, screen))  // InputPaint
SBX_TUNING_MENU_PAGE(821EF450, game::InputInteriorGrid(g, screen))  // InputInteriorGrid
SBX_TUNING_MENU_PAGE(821EB458, game::AnimateInteriorGrid(g, screen))  // AnimateInteriorGrid
