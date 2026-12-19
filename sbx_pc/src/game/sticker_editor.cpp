// The sticker editor (--native_tuning_pages): the car's eight areas of five
// sticker slots, a placed sticker's operations, and its edit, move, rotate,
// scale, order and pick pages. Their movie is movie 14.

#include <climits>
#include <cmath>
#include <cstring>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_makers.h"
#include "game/career.h"
#include "game/front_end_screens.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/stand_models.h"
#include "game/tuning_pages.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

SBX_SETTING_DECLARE(bool, native_tuning_pages);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;

constexpr int32_t kStickerMovie = 14;
constexpr int32_t kStickers = 199;

// The first 61 stickers' kind: 1 shows them on a slot's second node.
constexpr uint32_t kStickerKinds = 0x8200B550;
// The stickers' six groups (the picker's pages).
struct StickerGroup {
  i32_be first;
  i32_be last;
  i32_be count;
};
constexpr uint32_t kStickerGroups = 0x8200B508;
constexpr int32_t kGroups = 6;
// The areas' layouts by car id and area.
constexpr uint32_t kAreaLayouts = 0x8200B648;
constexpr int32_t kAreas = 8;
// The areas' bounds for a sticker's position.
constexpr uint32_t kAreaBounds = 0x8200C1C8;
constexpr uint32_t kMinusOne = 0x82001BD8;

// The sticker's node on a slot: the first is offset (824, 252), the second
// (816, 284), and its scale is the layout's times this.
constexpr float kFirstNodeScale = 0.78125f;
constexpr float kAngleIncrement = 1.0f;
constexpr float kLastAngle = 359.0f;
constexpr float kScaleIncrement = 0.01f;
constexpr float kSmallestScale = 0.1f;
constexpr float kLargestScale = 2.0f;

// The editor's pages (the screen's state) and the commands that run their
// movie steps.
enum Page : int32_t {
  kAreasPage = 38,
  kSlotsPage = 39,
  kOperatePage = 40,
  kEditPage = 41,
  kOrderPage = 42,
  kPickerPage = 43,
  kMovePage = 44,
  kRotatePage = 45,
  kScalePage = 46,
  kLookPage = 49,
  kSaveDialogPage = 50,
  kQuitDialogPage = 51,
  kRemoveDialogPage = 52,
  kExteriorPage = 61,
};
enum Command : int32_t {
  kOpenAreas = 32,
  kAreasStep = 33,
  kOpenSlots = 34,
  kSlotsStep = 35,
  kOpenOperate = 36,
  kOperateStep = 37,
  kOpenEdit = 38,
  kEditStep = 39,
  kOpenOrder = 40,
  kOrderStep = 41,
  kOrderMoved = 42,
  kOpenPicker = 43,
  kPickerStep = 44,
  kOpenMove = 45,
  kMoveStep = 46,
  kOpenRotate = 47,
  kRotateStep = 48,
  kOpenScale = 49,
  kScaleStep = 50,
  kOpenLook = 51,
  kOpenDialog = 52,
};

// The slot rows past the five slots: two buttons.
constexpr int32_t kFirstButton = 5;
constexpr int32_t kLastButton = 6;

// The stand's commands (GarageStage::Command, its camera's) for the view page.
constexpr uint32_t kFadeLayer = 0;

enum Action : uint32_t {
  kPreviewHold = 163,
  kSoloHold = 164,
  kCameraUp = 171,
  kCameraDown = 172,
  kZoomIn = 173,
  kZoomOut = 174,
};

bool On() { return SBX_GET(native_tuning_pages); }

UiMovie* StickerMovie() {
  return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kStickerMovie)));
}

void Show(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  g.Call(sub_8211ADD0, movie, scene, node);  // UiMovie::ShowNode
}

void Hide(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  g.Call(sub_8211AE18, movie, scene, node);  // UiMovie::HideNode
}

void Finish(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  UiMovieMoveNamedAnimation(movie, named, false);  // UnloopNamed
}

void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0);
  UiMovieMoveNamedAnimation(movie, named, true);  // LoopNamed
}

// The scrolling help line (sub-scene 2's node 0) shows text `text`.
void SetHelpText(Guest& g, UiMovie* movie, uint32_t text) {
  g.Call(sub_8211C7C8, movie, 2, 0);  // UiMovie::RestartScroll
  g.Call(sub_8211C3C8, movie, 2, 0, text);  // UiMovie::SetText
  g.Call(sub_8211C740, movie, 2, 0, 1u);  // UiMovie::ScrollText
}

uint32_t StandStage() { return At<StandScreens>(*At<u32_be>(kStandScreens))->holder.address; }

using base::TruncateToInt32;

float Fma(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }

bool SecondNode(int32_t sticker) {
  return sticker < 61 && *Element<i32_be>(kStickerKinds, uint32_t(sticker)) == 1;
}

uint32_t AreaSlot(const TuningScreen* screen, int32_t slot) {
  return uint32_t(int32_t(screen->editor_page)) * TuningScreen::kAreaSlots + uint32_t(slot);
}

i32_be& StickerId(TuningScreen* screen, int32_t slot) {
  return *Element<i32_be>(AddressOf(screen->sticker_ids), AreaSlot(screen, slot));
}

TuningDecal* Sticker(TuningScreen* screen, int32_t slot) {
  return Element<TuningDecal>(AddressOf(screen->stickers), AreaSlot(screen, slot));
}

i32_be& OrderEntry(TuningScreen* screen, int32_t index) {
  return *Element<i32_be>(AddressOf(screen->sticker_order), uint32_t(index));
}

const StickerGroup* Group(int32_t group) {
  return Element<StickerGroup>(kStickerGroups, uint32_t(group));
}

void Copy(Guest& g, void* to, const void* from) {
  g.Call(sub_8258CB90, to, from, uint32_t(sizeof(TuningDecal)));  // memcpy
}

// A new sticker sits at the area's middle, unturned, at full size.
void ResetDecal(TuningDecal* decal) {
  decal->x = 0;
  decal->y = 0;
  decal->flip = 0;
  decal->unknown_20 = 0;
  decal->angle = 0.0f;
  decal->scale = 1.0f;
}

// The screen goes to `page` and queues its movie step `command`.
void Go(TuningScreen* screen, int32_t page, int32_t command) {
  screen->state = page;
  StartTransition(screen->pages, command, -1, page);
}

// The page stays and queues `command`.
void Queue(TuningScreen* screen, int32_t command) {
  StartTransition(screen->pages, command, -1, screen->state);
}

// The slots or edit page's two buttons: right and left step between them.
void StepButton(i32_be& row, int32_t side) {
  if (row < kFirstButton) {
    row = kFirstButton;
  }
  row = side == -1 ? row - 1 : row + 1;
  if (row < kFirstButton) {
    row = kLastButton;
  }
  if (row > kLastButton) {
    row = kFirstButton;
  }
}

// The five slots' nodes when the solo hold changed; the current slot is the
// menu's row or the slot edited.
void ShowSlotsIfSoloChanged(Guest& g, TuningScreen* screen, bool by_row);

}  // namespace

// TuningScreen::UpdateSoloHold (sub_821F55B8) and UpdatePreviewHold
// (sub_821F5668): the hold follows its button; true when it changed.
bool UpdateHold(Guest& g, u32_be* hold, uint32_t action) {
  if (MapperReads(g, PlayerMapper(), ActionMapperSlots::kHeld, action)) {
    if (*hold != 0) {
      return false;
    }
    *hold = 1;
    return true;
  }
  if (*hold != 1) {
    return false;
  }
  *hold = 0;
  return true;
}

bool StickerOwned(const TuningScreen* screen, int32_t sticker) {
  if (sticker < 0) {
    return false;
  }
  const uint32_t bits = AddressOf(screen->save->unknown_104672);  // The owned stickers' bits.
  return (*Element<u32_be>(bits, uint32_t(sticker >> 5)) & (1u << (sticker & 31))) != 0;
}

// TuningScreen::StepUnlockedSticker (sub_821F5718): the sticker `steps` owned
// stickers away (loops forever when none is owned).
int32_t StepUnlockedSticker(const TuningScreen* screen, int32_t sticker, int32_t steps) {
  int32_t at = int32_t(uint32_t(sticker) + kStickers);
  while (steps != 0) {
    at = steps < 0 ? int32_t(uint32_t(at) - 1) : int32_t(uint32_t(at) + 1);
    if (StickerOwned(screen, at % kStickers)) {
      steps += steps < 0 ? 1 : -1;
    }
  }
  return at % kStickers;
}

// TuningScreen::ShowSlotNode (sub_821F6390): slot `slot`'s node for its
// sticker; while one slot is shown alone the others are hidden.
void ShowSlotNode(Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot,
                  int32_t current) {
  UiMovie* movie = StickerMovie();
  const int32_t first = 2 * slot + 19;
  const int32_t second = 2 * (slot + 10);
  if (screen->solo_hold != 0 && slot != current && current < TuningScreen::kAreaSlots) {
    Hide(g, movie, -1, first);
  } else if (SecondNode(sticker)) {
    Hide(g, movie, -1, first);
    Show(g, movie, -1, second);
    return;
  } else {
    Show(g, movie, -1, first);
  }
  Hide(g, movie, -1, second);
}

// TuningScreen::PlaceStickerNode (sub_821F6480): the slot's node placed,
// turned, scaled and flipped as the decal, by the area's layout for the car.
void PlaceStickerNode(Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot,
                      const TuningDecal* decal) {
  UiMovie* movie = StickerMovie();
  const Car* car = At<Car>(AddressOf(screen->save->garage.Selected().car));
  const TuningLayout layout = *Element<TuningLayout>(
      kAreaLayouts, uint32_t(car->car_id) * kAreas + uint32_t(int32_t(screen->editor_page)));
  const bool second = SecondNode(sticker);
  const int32_t node_index = second ? 2 * (slot + 10) : 2 * slot + 19;
  const int32_t base_x = second ? 816 : 824;
  const int32_t base_y = second ? 284 : 252;
  // Looked up twice, as the game does: the flip goes to the first.
  MoviePicture* flipped = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, -1, node_index));
  MoviePicture* node = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, -1, node_index));
  const float position_scale = layout.position_scale;
  node->node.x = Fma(float(decal->x), position_scale,
                     float(int32_t(uint32_t(layout.x) + uint32_t(base_x))));
  node->node.y = Fma(float(decal->y), position_scale,
                     float(int32_t(uint32_t(layout.y) + uint32_t(base_y))));
  node->node.pivot_x = TruncateToInt32(double(flipped->width * 0.5f));
  node->node.pivot_y = TruncateToInt32(double(flipped->height * 0.5f));
  node->node.rotation = decal->angle;
  if (second) {
    node->node.scale_x = layout.size_scale * decal->scale;
    node->node.scale_y = layout.size_scale * decal->scale;
  } else {
    node->node.scale_x = layout.size_scale * decal->scale * kFirstNodeScale;
    node->node.scale_y = layout.size_scale * decal->scale * kFirstNodeScale;
  }
  flipped->flip_x = decal->flip;
}

// TuningScreen::ShowSlotImage (sub_821F8720): slot `slot`'s texture shows
// the sticker's image (none: below 0).
void ShowSlotImage(Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot) {
  DecalImagesSetSlot(g, &screen->decal_images, -1, 2 * slot + 19, 2 * (slot + 10),
                     2 * uint32_t(slot + 95), 2 * uint32_t(slot) + 191, sticker,
                     SecondNode(sticker) ? 0 : 1);
}

// TuningScreen::ShowStickerListImage (sub_821F8778): the area list's
// image `index` (sub-scene 30).
void ShowStickerListImage(Guest& g, TuningScreen* screen, int32_t sticker, int32_t index) {
  const uint32_t first = SecondNode(sticker) ? 0 : 1;
  if (index == 0) {
    DecalImagesSetSlot(g, &screen->decal_images, 30, 14, 15, 173, 174, sticker, first);
    return;
  }
  DecalImagesSetSlot(g, &screen->decal_images, 30, 5 * index + 14, 5 * (index + 3),
                     2 * uint32_t(index + 87), 2 * uint32_t(index) + 175, sticker, first);
}

// TuningScreen::RestoreAreaDecals (sub_821F4FB0): the area's stickers back
// to their saved copies.
void RestoreAreaDecals(Guest& g, TuningScreen* screen, int32_t area) {
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    const uint32_t index = uint32_t(area) * TuningScreen::kAreaSlots + uint32_t(slot);
    *Element<i32_be>(AddressOf(screen->sticker_ids), index) =
        *Element<i32_be>(AddressOf(screen->saved_sticker_ids), index);
    Copy(g, Element<TuningDecal>(AddressOf(screen->stickers), index),
         Element<TuningDecal>(AddressOf(screen->saved_stickers), index));
  }
}

// TuningScreen::SaveAreaDecals (sub_821F5008): the area's stickers kept as
// its saved copies.
void SaveAreaDecals(Guest& g, TuningScreen* screen, int32_t area) {
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    const uint32_t index = uint32_t(area) * TuningScreen::kAreaSlots + uint32_t(slot);
    *Element<i32_be>(AddressOf(screen->saved_sticker_ids), index) =
        *Element<i32_be>(AddressOf(screen->sticker_ids), index);
    Copy(g, Element<TuningDecal>(AddressOf(screen->saved_stickers), index),
         Element<TuningDecal>(AddressOf(screen->stickers), index));
  }
}

// TuningScreen::ResetStickerEditor (sub_821F6760): the editor's cursors
// back to the first area and slot.
void ResetStickerEditor(TuningScreen* screen) {
  const Car* car = At<Car>(AddressOf(screen->save->garage.Selected().car));
  screen->busy_icon[0] = 0;
  screen->editor_page = 0;
  screen->editor_slot = 0;
  screen->editor_operation = 0;
  screen->edit_row = 0;
  screen->order_slot = 0;
  screen->image_group = 0;
  screen->picked_image = 0;
  screen->unknown_33508 = car->car_id == 0 ? 1 : 0;
}

// TuningScreen::GarageDecal (sub_821F67E8): the garage car's decal for an
// area's slot (none for other areas).
Decal* GarageDecal(TuningScreen* screen, int32_t area, int32_t slot) {
  // Each area's first decal in the car's 40.
  constexpr int32_t kAreaFirstDecal[kAreas] = {0, 10, 5, 15, 20, 25, 35, 30};
  Car* car = At<Car>(AddressOf(screen->save->garage.Selected().car));
  if (uint32_t(area) >= uint32_t(kAreas)) {
    return nullptr;
  }
  return Element<Decal>(AddressOf(car->decals_288), uint32_t(kAreaFirstDecal[area] + slot));
}

// TuningScreen::StoreStickers (sub_821F68B8): the saved stickers written to
// the garage car's decals (areas 2 and 7 mirrored, the angle in radians).
void StoreStickers(TuningScreen* screen) {
  const float kRadiansPerDegree = std::bit_cast<float>(0x3C8EFA35u);
  constexpr float kFullTurn = 360.0f;
  // -1 read from the image: a multiply keeps a NaN as it is, where a constant
  // folded to a negation would flip its sign.
  const float kMirror = *At<f32_be>(kMinusOne);
  for (int32_t area = 0; area < kAreas; area++) {
    const bool mirrored = area == 2 || area == 7;
    for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
      const uint32_t index = uint32_t(area) * TuningScreen::kAreaSlots + uint32_t(slot);
      const TuningDecal& from = screen->saved_stickers[index];
      Decal* decal = GarageDecal(screen, area, slot);
      decal->image = int32_t(screen->saved_sticker_ids[index]);
      const int32_t x = from.x;
      decal->unknown_8[0] = float(mirrored ? int32_t(0u - uint32_t(x)) : x);
      decal->unknown_8[1] = float(int32_t(from.y));
      float angle = from.angle;
      uint32_t flip = from.flip;
      if (mirrored) {
        angle = (angle - kFullTurn) * kMirror;
        flip = flip == 0 ? 1 : 0;
      }
      decal->unknown_8[2] = angle * kRadiansPerDegree;
      float scale = from.scale;
      if (flip == 1) {
        scale = scale * kMirror;
      }
      decal->scale[0] = scale;
      decal->scale[1] = from.scale;
    }
  }
}

// TuningScreen::LoadStickers (sub_821F69E0): the saved stickers read back
// from the garage car's decals, then each area's put on the editor's.
void LoadStickers(Guest& g, TuningScreen* screen) {
  const float kDegreesPerRadian = std::bit_cast<float>(0x42652EE1u);
  constexpr float kFullTurn = 360.0f;
  // -1 read from the image: a multiply keeps a NaN as it is, where a constant
  // folded to a negation would flip its sign.
  const float kMirror = *At<f32_be>(kMinusOne);
  for (int32_t area = 0; area < kAreas; area++) {
    const bool mirrored = area == 2 || area == 7;
    for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
      const uint32_t index = uint32_t(area) * TuningScreen::kAreaSlots + uint32_t(slot);
      const Decal* decal = GarageDecal(screen, area, slot);
      screen->saved_sticker_ids[index] = int32_t(decal->image);
      TuningDecal& to = screen->saved_stickers[index];
      ResetDecal(&to);
      if (decal->image <= -1) {
        continue;
      }
      to.x = TruncateToInt32(double(mirrored ? decal->unknown_8[0] * kMirror : float(decal->unknown_8[0])));
      to.y = TruncateToInt32(double(float(decal->unknown_8[1])));
      // A negative scale is a flip; mirrored areas flip back.
      const bool negative = decal->scale[0] < 0.0f;
      const bool flipped = mirrored ? !negative : negative;
      const float angle = decal->unknown_8[2] * kDegreesPerRadian;
      to.angle = mirrored ? Fma(angle, kMirror, kFullTurn) : angle;
      if (flipped) {
        to.scale = decal->scale[0] * kMirror;
        to.flip = 1;
      } else {
        to.scale = decal->scale[0];
        to.flip = 0;
      }
      to.scale = decal->scale[1];
    }
    RestoreAreaDecals(g, screen, area);
  }
}

// TuningScreen::SetStickerEditTexts (sub_821F6240): the edit page's labels
// and the decal's position, angle, scale and flip.
void SetStickerEditTexts(Guest& g, TuningScreen* screen) {
  constexpr uint32_t kNumber = 8;
  constexpr uint32_t kScale = 453;
  UiMovie* movie = StickerMovie();
  g.Call(sub_8211C3C8, movie, -1, 41, 463u);  // UiMovie::SetText
  g.Call(sub_8211C3C8, movie, -1, 43, 464u);
  g.Call(sub_8211C3C8, movie, -1, 45, 458u);
  g.Call(sub_8211C3C8, movie, -1, 46, 459u);
  g.Call(sub_8211C3C8, movie, -1, 47, 460u);
  g.Call(sub_8211C3C8, movie, -1, 36, kNumber, uint32_t(screen->decal.x));
  g.Call(sub_8211C3C8, movie, -1, 37, kNumber, uint32_t(screen->decal.y));
  g.Call(sub_8211C3C8, movie, -1, 38, kNumber,
         uint32_t(TruncateToInt32(double(float(screen->decal.angle)))));
  const double scale = double(float(screen->decal.scale));
  g.ctx.f1.f64 = scale;
  g.Call(sub_8211C3C8, movie, -1, 39, kScale, std::bit_cast<uint64_t>(scale));
  g.Call(sub_8211C3C8, movie, -1, 40, screen->decal.flip == 0 ? 1u : 0u);
}

// TuningScreen::AnimateStickerOperate (sub_821F5838): the operations list's
// highlight and help line.
void AnimateStickerOperate(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  const int32_t row = screen->editor_menu->row;
  for (int32_t named = 49; named < 53; named++) {
    Finish(g, movie, named);
  }
  if (!show) {
    UiMovieFinishNamed(g, movie, screen->editor_slot + 173);
    g.Call(sub_8211DFE8, movie, screen->editor_slot + 173, 1u);  // UiMovie::MoveAnimation
    return;
  }
  PlayLooped(g, movie, row + 49);
  SetHelpText(g, movie, uint32_t(row) + 828);
}

// TuningScreen::AnimateStickerSlots (sub_821F6D70): the slots page's
// highlight (a slot or a button) and the slots' nodes.
void AnimateStickerSlots(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  const int32_t row = screen->editor_menu->row;
  for (int32_t named = 168; named < 173; named++) {
    Finish(g, movie, named);
  }
  for (int32_t named : {46, 178, 44, 45}) {
    Finish(g, movie, named);
  }
  if (!show) {
    return;
  }
  if (row < kFirstButton) {
    PlayLooped(g, movie, row + 168);
    PlayLooped(g, movie, 46);
  } else {
    PlayLooped(g, movie, 178);
    PlayLooped(g, movie, screen->editor_slot <= kFirstButton ? 44 : 45);
  }
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    ShowSlotNode(g, screen, StickerId(screen, slot), slot, row);
  }
}

// TuningScreen::AnimateStickerEditMenu (sub_821F7088): the edit page's
// highlight, help line and values.
void AnimateStickerEditMenu(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  const int32_t row = screen->editor_menu->row;
  for (int32_t named = 130; named < 135; named++) {
    Finish(g, movie, named - 38);
    Finish(g, movie, named);
  }
  for (int32_t named : {98, 99, 136, 137}) {
    Finish(g, movie, named);
  }
  if (!show) {
    Finish(g, movie, screen->editor_slot + 173);
    return;
  }
  if (row < kFirstButton) {
    PlayLooped(g, movie, row + 92);
    PlayLooped(g, movie, row + 130);
  } else if (screen->edit_row <= kFirstButton) {
    PlayLooped(g, movie, 98);
    PlayLooped(g, movie, 136);
  } else {
    PlayLooped(g, movie, 99);
    PlayLooped(g, movie, 137);
  }
  uint32_t text;
  if (row < 4) {
    text = uint32_t(row) + 834;
  } else if (row == 4) {
    text = 839;
  } else {
    text = screen->edit_row <= kFirstButton ? 840 : 841;
  }
  SetHelpText(g, movie, text);
  SetStickerEditTexts(g, screen);
}

// TuningScreen::AnimateStickerAreas (sub_821F8820): the stand's camera on
// the area, the areas list's highlight and the slots' placeholders.
void AnimateStickerAreas(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  const int32_t row = screen->editor_menu->row;
  g.Call(sub_8217DFF0, StandStage(), row + 42);  // GarageStage::Command
  for (int32_t named = 6; named < 14; named++) {
    Finish(g, movie, named);
  }
  if (!show) {
    return;
  }
  if (screen->unknown_33508 != 0 && (row == 6 || row == 7)) {
    // Areas 6 and 7 can't be picked: their flash.
    UiMoviePlayNamed(g, movie, 30, 0, 0, 0, 0);
    UiMovieFinishNamed(g, movie, 30);
    UiMoviePlayNamed(g, movie, 31, 1, 1, 0, 0);
    UiMovieFinishNamed(g, movie, 31);
  } else {
    PlayLooped(g, movie, row + 6);
  }
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    ShowSlotImage(g, screen, -1, slot);
  }
}

// TuningScreen::ShowStickerOrder (sub_821F9B80): the order page's arrows and
// the slots in their new order.
void ShowStickerOrder(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  if (!show) {
    return;
  }
  const int32_t row = screen->editor_menu->row;
  if (row > 0) {
    Show(g, movie, 30, 2 * screen->order_slot + 47);
  } else {
    Hide(g, movie, 30, 2 * screen->order_slot + 47);
  }
  if (row < 4) {
    Show(g, movie, 30, 2 * (screen->order_slot + 24));
  } else {
    Hide(g, movie, 30, 2 * (screen->order_slot + 24));
  }
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    const int32_t sticker = StickerId(screen, OrderEntry(screen, slot));
    ShowSlotImage(g, screen, sticker, slot);
    PlaceStickerNode(g, screen, sticker, slot, Sticker(screen, OrderEntry(screen, slot)));
    ShowSlotNode(g, screen, sticker, slot, row);
  }
}

// TuningScreen::ShowStickerPicker (sub_821F9CA0): the picked sticker on its
// slot, the six owned stickers around it, its name, group and number.
void ShowStickerPicker(Guest& g, TuningScreen* screen, bool show) {
  UiMovie* movie = StickerMovie();
  if (!show) {
    Finish(g, movie, screen->editor_slot + 173);
    Finish(g, movie, 159);
    return;
  }
  const int32_t picked = screen->editor_menu->row;
  ShowSlotImage(g, screen, picked, screen->editor_slot);
  PlaceStickerNode(g, screen, picked, screen->editor_slot, &screen->decal);
  for (int32_t i = 0; i < 6; i++) {
    const int32_t sticker = StepUnlockedSticker(screen, screen->editor_menu->row, i - 2);
    DecalImagesSetSlot(g, &screen->decal_images, 29, 22 + 4 * i, 23 + 4 * i,
                       159 + 2 * uint32_t(i), 160 + 2 * uint32_t(i), sticker,
                       SecondNode(sticker) ? 0 : 1);
  }
  const int32_t row = screen->editor_menu->row;
  g.Call(sub_8211C3C8, movie, 29, 1, uint32_t(row) + 1448);  // UiMovie::SetText: its name
  screen->image_group = kGroups - 1;
  for (int32_t group = 0; group < kGroups; group++) {
    if (row <= Group(group)->last) {
      screen->image_group = group;
      break;
    }
  }
  g.Call(sub_8211C3C8, movie, 29, 9, uint32_t(screen->image_group) + 1243);
  g.Call(sub_8211C3C8, movie, 29, 6, 450u);
  g.Call(sub_8211C3C8, movie, 29, 7, 8u, uint32_t(row) + 1);
  g.Call(sub_8211C3C8, movie, 29, 8, 8u, uint32_t(kStickers));
}

namespace {

void ShowSlotsIfSoloChanged(Guest& g, TuningScreen* screen, bool by_row) {
  if (!UpdateHold(g, &screen->solo_hold, kSoloHold)) {
    return;
  }
  for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
    ShowSlotNode(g, screen, StickerId(screen, slot), slot,
                 by_row ? int32_t(screen->editor_menu->row) : int32_t(screen->editor_slot));
  }
}

}  // namespace

// TuningScreen::InputStickerView (sub_821F5320): the free look at the car:
// A or B back to the edit page; the stand's camera on the other buttons.
void InputStickerView(Guest& g, TuningScreen* screen) {
  constexpr int32_t kStandEditView = 4;
  ActionMapperEntry* mapper = PlayerMapper();
  if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kMenuAccept) ||
      MapperReads(g, mapper, ActionMapperSlots::kPressed, kMenuCancel)) {
    PlayMenuSound(g, 2);
    screen->unknown_9720 = 1;
    Go(screen, kEditPage, kOpenEdit);
    screen->stand_action = kStandEditView;
  }
  const auto camera = [&](uint32_t step) {
    g.Call(sub_8217E7E0, StandStage(), step);  // GarageStage's camera step
  };
  const auto command = [&](uint32_t step) {
    g.Call(sub_8217DFF0, StandStage(), step);  // GarageStage::Command
  };
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kPreviewHold)) {
    camera(4);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kSoloHold)) {
    camera(5);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kZoomIn)) {
    command(1);
    command(9);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kZoomOut)) {
    command(1);
    command(10);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kCameraUp)) {
    command(1);
    camera(0);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kCameraDown)) {
    command(1);
    camera(1);
  }
}

// TuningScreen::InputStickerAreas (sub_821F9E80): the eight areas; A opens
// the area's slots, B goes back to the exterior page.
void InputStickerAreas(Guest& g, TuningScreen* screen) {
  constexpr int32_t kStandAreaView = 1;
  MenuCursorUpdate(g, screen->editor_menu);
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
    Queue(screen, kAreasStep);
    return;
  }
  if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->unknown_33508 != 0 && (menu->row == 6 || menu->row == 7)) {
      PlayMenuSound(g, 3);
      return;
    }
    PlayMenuSound(g, 0);
    screen->editor_slot = 0;
    screen->solo_hold = 0;
    screen->editor_page = int32_t(screen->editor_menu->row);
    Go(screen, kSlotsPage, kOpenSlots);
    AnimateStickerAreas(g, screen, false);
    RestoreAreaDecals(g, screen, screen->editor_page);
    screen->stand_action = kStandAreaView;
    return;
  }
  if (!MenuCursorPressed(g, screen->editor_menu, kMenuCancel)) {
    return;
  }
  PlayMenuSound(g, 2);
  ScreenPages* pages = screen->pages;
  screen->state = kExteriorPage;
  pages->page = kExteriorPage;
  pages->next = kExteriorPage;
  pages->unknown_8 = kExteriorPage;
  pages->unknown_20 = -1;
  pages->pending = -1;
  pages->unknown_24 = 0;
  pages->pending_after = -1;
  ScreenFadesFadeOut(15, 0, 0, 0, kFadeLayer);
  AnimateStickerAreas(g, screen, false);
}

// TuningScreen::InputStickerSlots (sub_821F7370): an area's five slots and
// two buttons (save, quit); A on an empty slot picks a sticker, on a placed
// one opens its operations.
void InputStickerSlots(Guest& g, TuningScreen* screen) {
  MenuCursorUpdate(g, screen->editor_menu);
  ShowSlotsIfSoloChanged(g, screen, true);
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
  } else if (menu->row == kFirstButton && menu->side != 0) {
    PlayMenuSound(g, 4);
    StepButton(screen->editor_slot, screen->editor_menu->side);
  } else if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 0);
    const int32_t row = screen->editor_menu->row;
    if (row < kFirstButton) {
      screen->editor_slot = row;
    } else if (screen->editor_slot != kLastButton) {
      screen->editor_slot = kFirstButton;
    }
    const int32_t slot = screen->editor_slot;
    if (slot == kFirstButton) {
      Go(screen, kSaveDialogPage, kOpenDialog);
      return;
    }
    if (slot > kFirstButton) {
      Go(screen, kQuitDialogPage, kOpenDialog);
      return;
    }
    if (StickerId(screen, slot) == -1) {
      ResetDecal(&screen->decal);
      screen->picked_image = 0;
      screen->image_group = 0;
      screen->picker_wait = 0;
      Go(screen, kPickerPage, kOpenPicker);
    } else {
      screen->editor_operation = 0;
      Go(screen, kOperatePage, kOpenOperate);
    }
    AnimateStickerSlots(g, screen, false);
    return;
  } else if (MenuCursorPressed(g, screen->editor_menu, kMenuCancel)) {
    PlayMenuSound(g, 2);
    screen->editor_slot = kLastButton;
    menu = screen->editor_menu;
    menu->previous_row = int32_t(menu->row);
    menu->row = kFirstButton;
  } else {
    return;
  }
  Queue(screen, kSlotsStep);
}

// TuningScreen::InputStickerOperate (sub_821F7648): a placed sticker's
// operations: edit, order, another image, remove.
void InputStickerOperate(Guest& g, TuningScreen* screen) {
  enum Operation : int32_t { kEdit, kOrder, kImage, kRemove };
  MenuCursorUpdate(g, screen->editor_menu);
  ShowSlotsIfSoloChanged(g, screen, false);
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
    Queue(screen, kOperateStep);
    return;
  }
  if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 0);
    const int32_t operation = screen->editor_menu->row;
    screen->editor_operation = operation;
    if (operation == kEdit) {
      Copy(g, &screen->decal, Sticker(screen, screen->editor_slot));
      screen->edit_row = 0;
      Go(screen, kEditPage, kOpenEdit);
    } else if (operation == kOrder) {
      screen->order_slot = int32_t(screen->editor_slot);
      for (int32_t i = 0; i < TuningScreen::kAreaSlots; i++) {
        screen->sticker_order[i] = i;
      }
      Go(screen, kOrderPage, kOpenOrder);
    } else if (operation == kImage) {
      ResetDecal(&screen->decal);
      screen->image_group = 0;
      screen->picked_image = 0;
      const int32_t sticker = StickerId(screen, screen->editor_slot);
      if (sticker > -1) {
        screen->picked_image = sticker;
      }
      screen->picker_wait = 0;
      Go(screen, kPickerPage, kOpenPicker);
    } else {
      screen->sticker_dialog_row = 0;
      Go(screen, kRemoveDialogPage, kOpenDialog);
    }
    if (screen->editor_operation != kRemove) {
      AnimateStickerOperate(g, screen, false);
    }
    return;
  }
  if (!MenuCursorPressed(g, screen->editor_menu, kMenuCancel) || screen->solo_hold != 0) {
    return;
  }
  PlayMenuSound(g, 2);
  screen->unknown_9720 = 1;
  Go(screen, kSlotsPage, kOpenSlots);
  AnimateStickerOperate(g, screen, false);
}

// TuningScreen::InputStickerEdit (sub_821F7928): the edit page's rows (move,
// rotate, scale, flip, the free look) and two buttons (keep, cancel).
void InputStickerEdit(Guest& g, TuningScreen* screen) {
  enum Row : int32_t { kMove, kRotate, kScale, kFlip, kLook, kKeep };
  constexpr int32_t kStandEditLook = 3;
  MenuCursorUpdate(g, screen->editor_menu);
  ShowSlotsIfSoloChanged(g, screen, false);
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
  } else if (menu->row == kFirstButton && menu->side != 0) {
    PlayMenuSound(g, 4);
    StepButton(screen->edit_row, screen->editor_menu->side);
  } else if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 0);
    if (screen->edit_row != kLastButton) {
      screen->edit_row = int32_t(screen->editor_menu->row);
    }
    Copy(g, &screen->decal_backup, &screen->decal);
    switch (int32_t(screen->edit_row)) {
      case kMove:
        Go(screen, kMovePage, kOpenMove);
        break;
      case kRotate:
        Go(screen, kRotatePage, kOpenRotate);
        break;
      case kScale:
        Go(screen, kScalePage, kOpenScale);
        break;
      case kFlip:
        screen->decal.flip = screen->decal.flip == 0 ? 1 : 0;
        PlaceStickerNode(g, screen, StickerId(screen, screen->editor_slot), screen->editor_slot,
                         &screen->decal);
        break;
      case kLook:
        Go(screen, kLookPage, kOpenLook);
        screen->stand_action = kStandEditLook;
        break;
      case kKeep:
        screen->unknown_9720 = 1;
        Go(screen, kSlotsPage, kOpenSlots);
        Copy(g, Sticker(screen, screen->editor_slot), &screen->decal);
        break;
      default:
        screen->unknown_9720 = 1;
        Go(screen, kOperatePage, kOpenOperate);
        break;
    }
    AnimateStickerEditMenu(g, screen, screen->edit_row == kFlip);
    return;
  } else if (MenuCursorPressed(g, screen->editor_menu, kMenuCancel)) {
    PlayMenuSound(g, 2);
    screen->edit_row = kLastButton;
    menu = screen->editor_menu;
    menu->previous_row = int32_t(menu->row);
    menu->row = kFirstButton;
  } else {
    return;
  }
  Queue(screen, kEditStep);
}

namespace {

// The move, rotate and scale pages' A (keep) and B (put the backup back):
// both back to the edit page.
bool LeaveDecalPage(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper) {
  if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return true;
    }
    PlayMenuSound(g, 0);
  } else if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kMenuCancel)) {
    if (screen->solo_hold != 0) {
      return true;
    }
    PlayMenuSound(g, 2);
    Copy(g, &screen->decal, &screen->decal_backup);
  } else {
    return false;
  }
  screen->unknown_9720 = 1;
  Go(screen, kEditPage, kOpenEdit);
  return true;
}

bool Fired(Guest& g, ActionMapperEntry* mapper, uint32_t action, uint32_t alternate) {
  return MapperReads(g, mapper, ActionMapperSlots::kFired, action) ||
         MapperReads(g, mapper, ActionMapperSlots::kFired, alternate);
}

}  // namespace

// TuningScreen::InputStickerMove (sub_821F7CC0): the pad moves the decal a
// unit inside the area's bounds.
void InputStickerMove(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  ShowSlotsIfSoloChanged(g, screen, false);
  const auto bounds = [&] {
    return Element<TuningDecalBounds>(kAreaBounds, uint32_t(int32_t(screen->editor_page)));
  };
  TuningDecal& decal = screen->decal;
  if (Fired(g, mapper, kMenuUp, kMenuUpAlternate)) {
    if (bounds()->y_min < decal.y) {
      decal.y = decal.y - 1;
    }
  } else if (Fired(g, mapper, kMenuDown, kMenuDownAlternate)) {
    if (bounds()->y_max > decal.y) {
      decal.y = decal.y + 1;
    }
  } else if (Fired(g, mapper, kMenuLeft, kMenuLeftAlternate)) {
    if (bounds()->x_min < decal.x) {
      decal.x = decal.x - 1;
    }
  } else if (Fired(g, mapper, kMenuRight, kMenuRightAlternate)) {
    if (bounds()->x_max > decal.x) {
      decal.x = decal.x + 1;
    }
  } else {
    LeaveDecalPage(g, screen, mapper);
    return;
  }
  Queue(screen, kMoveStep);
}

// TuningScreen::InputStickerRotate (sub_821F8048): left and right turn the
// decal a degree, wrapping between 0 and 359.
void InputStickerRotate(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  ShowSlotsIfSoloChanged(g, screen, false);
  f32_be& angle = screen->decal.angle;
  if (Fired(g, mapper, kMenuLeft, kMenuLeftAlternate)) {
    angle = angle - kAngleIncrement;
    if (angle < 0.0f) {
      angle = kLastAngle;
    }
  } else if (Fired(g, mapper, kMenuRight, kMenuRightAlternate)) {
    angle = angle + kAngleIncrement;
    if (angle > kLastAngle) {
      angle = 0.0f;
    }
  } else {
    LeaveDecalPage(g, screen, mapper);
    return;
  }
  Queue(screen, kRotateStep);
}

// TuningScreen::InputStickerScale (sub_821F82D0): left and right scale the
// decal by 0.01 between 0.1 and 2.
void InputStickerScale(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  ShowSlotsIfSoloChanged(g, screen, false);
  f32_be& scale = screen->decal.scale;
  if (Fired(g, mapper, kMenuLeft, kMenuLeftAlternate)) {
    scale = scale - kScaleIncrement;
    if (scale < kSmallestScale) {
      scale = kSmallestScale;
    }
  } else if (Fired(g, mapper, kMenuRight, kMenuRightAlternate)) {
    scale = scale + kScaleIncrement;
    if (scale > kLargestScale) {
      scale = kLargestScale;
    }
  } else {
    LeaveDecalPage(g, screen, mapper);
    return;
  }
  Queue(screen, kScaleStep);
}

// TuningScreen::InputStickerOrder (sub_821FA058):
// the slot moves through the area's order; A keeps the new order.
void InputStickerOrder(Guest& g, TuningScreen* screen) {
  // Back from a move's movie step: again until the slot is back in place.
  const auto step_or_back = [&] {
    const int32_t slot = screen->order_slot;
    if (slot != OrderEntry(screen, slot)) {
      Queue(screen, kOrderMoved);
    } else {
      Go(screen, kOperatePage, kOpenOperate);
    }
  };
  if (screen->unknown_9720 != 0) {
    step_or_back();
    return;
  }
  MenuCursorUpdate(g, screen->editor_menu);
  if (UpdateHold(g, &screen->solo_hold, kSoloHold)) {
    for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
      ShowSlotNode(g, screen, StickerId(screen, OrderEntry(screen, slot)), slot,
                   screen->editor_menu->row);
    }
  }
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
    menu = screen->editor_menu;
    OrderEntry(screen, menu->previous_row) = int32_t(OrderEntry(screen, menu->row));
    OrderEntry(screen, screen->editor_menu->row) = int32_t(screen->order_slot);
    Queue(screen, kOrderStep);
    return;
  }
  if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 0);
    const int32_t row = screen->editor_menu->row;
    screen->order_slot = row;
    screen->editor_slot = row;
    // The area's stickers and ids copied aside, then put back in the new order.
    constexpr uint32_t kIdsCopy = 80;
    constexpr uint32_t kStickersCopy = 112;
    guest::StackFrame frame(g.ctx, 272);
    std::memcpy(At<void>(frame.Local(kStickersCopy)), Sticker(screen, 0),
                TuningScreen::kAreaSlots * sizeof(TuningDecal));
    std::memcpy(At<void>(frame.Local(kIdsCopy)), &StickerId(screen, 0),
                TuningScreen::kAreaSlots * sizeof(i32_be));
    for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
      const uint32_t from = uint32_t(int32_t(OrderEntry(screen, slot)));
      StickerId(screen, slot) = int32_t(*Element<i32_be>(frame.Local(kIdsCopy), from));
      Copy(g, Sticker(screen, slot), Element<TuningDecal>(frame.Local(kStickersCopy), from));
    }
    screen->unknown_9720 = 1;
    Go(screen, kSlotsPage, kOpenSlots);
  } else if (MenuCursorPressed(g, screen->editor_menu, kMenuCancel)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 2);
    const int32_t row = screen->editor_menu->row;
    screen->unknown_9720 = 1;
    screen->order_slot = row;
    step_or_back();
  } else {
    return;
  }
  ShowStickerOrder(g, screen, false);
}

// TuningScreen::InputStickerPicker (sub_821FA3B0): the sticker for the slot;
// the shoulders jump to the group before or after (its first owned sticker).
void InputStickerPicker(Guest& g, TuningScreen* screen) {
  constexpr int32_t kWait = 2;
  ActionMapperEntry* mapper = PlayerMapper();
  if (screen->picker_wait > 0) {
    screen->picker_wait = screen->picker_wait - 1;
    return;
  }
  MenuCursorUpdate(g, screen->editor_menu);
  if (UpdateHold(g, &screen->solo_hold, kSoloHold)) {
    for (int32_t slot = 0; slot < TuningScreen::kAreaSlots; slot++) {
      const int32_t current = screen->editor_slot;
      const int32_t sticker =
          current == slot ? int32_t(screen->editor_menu->row) : int32_t(StickerId(screen, slot));
      ShowSlotNode(g, screen, sticker, slot, current);
    }
  }
  if (UpdateHold(g, &screen->preview_hold, kPreviewHold)) {
    if (screen->preview_hold == 1) {
      Copy(g, &screen->decal, Sticker(screen, screen->editor_slot));
    } else {
      ResetDecal(&screen->decal);
    }
    PlaceStickerNode(g, screen, screen->editor_menu->row, screen->editor_slot, &screen->decal);
  }
  // The first owned sticker of the group from `sticker` on, or past its last.
  const auto scan = [&](int32_t sticker) {
    while (sticker <= Group(screen->image_group)->last && !StickerOwned(screen, sticker)) {
      sticker++;
    }
    return sticker;
  };
  int32_t sticker;
  bool jumped = false;
  if (MapperReads(g, mapper, ActionMapperSlots::kFired, kMenuLeftShoulder)) {
    do {
      screen->image_group = screen->image_group - 1;
      if (int32_t(screen->image_group) < 0) {
        screen->image_group = kGroups - 1;
      }
      sticker = scan(Group(screen->image_group)->first);
    } while (!StickerOwned(screen, sticker));
    jumped = true;
  } else if (MapperReads(g, mapper, ActionMapperSlots::kFired, kMenuRightShoulder)) {
    int32_t group = screen->image_group;
    do {
      group = int32_t(uint32_t(group) + 1) % kGroups;
      screen->image_group = group;
      sticker = scan(Group(group)->first);
    } while (!StickerOwned(screen, sticker));
    jumped = true;
  }
  if (jumped) {
    PlayMenuSound(g, 4);
    MenuCursor* menu = screen->editor_menu;
    const int32_t row = menu->row;
    menu->row = sticker;
    menu->previous_row = row;
    menu = screen->editor_menu;
    menu->up_down_locked = 1;
    menu->left_right_step_rows = 1;
    menu->shoulders_step_rows = 0;
    screen->picker_wait = kWait;
    ShowStickerPicker(g, screen, true);
    return;
  }
  MenuCursor* menu = screen->editor_menu;
  if (menu->moved != 0) {
    PlayMenuSound(g, 4);
    screen->picker_wait = kWait;
    Queue(screen, kPickerStep);
    return;
  }
  if (MenuCursorPressed(g, menu, kMenuAccept)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 0);
    screen->edit_row = 0;
    screen->picked_image = int32_t(screen->editor_menu->row);
    Go(screen, kEditPage, kOpenEdit);
    StickerId(screen, screen->editor_slot) = int32_t(screen->picked_image);
  } else if (MenuCursorPressed(g, screen->editor_menu, kMenuCancel)) {
    if (screen->solo_hold != 0) {
      return;
    }
    PlayMenuSound(g, 2);
    const int32_t before = screen->pages->unknown_8;
    if (before == kOperatePage) {
      screen->unknown_9720 = 1;
      Go(screen, kOperatePage, kOpenOperate);
    } else if (before == kSlotsPage) {
      screen->unknown_9720 = 1;
      Go(screen, kSlotsPage, kOpenSlots);
    }
  } else {
    return;
  }
  ShowStickerPicker(g, screen, false);
}

// TuningScreen::OnStickerDialogYes (sub_821F8548): the remove dialog empties
// the slot; the save and quit dialogs go back to the areas (save: the area's
// stickers saved, written to the car and the save's rank updated).
void OnStickerDialogYes(Guest& g, TuningScreen* screen) {
  constexpr int32_t kCloseDialog = 53;
  constexpr int32_t kStandAreas = 2;
  // The pages machine shows `page` at once.
  const auto set_page = [](ScreenPages* pages, int32_t page) {
    pages->next = page;
    pages->page = page;
    pages->unknown_8 = page;
    pages->unknown_20 = -1;
    pages->pending = -1;
    pages->unknown_24 = 0;
  };
  const int32_t state = screen->state;
  if (state == kRemoveDialogPage) {
    screen->refresh = 1;
    screen->unknown_9720 = 1;
    set_page(screen->pages, kRemoveDialogPage);
    screen->state = kSlotsPage;
    StartTransition(screen->pages, kCloseDialog, kOpenSlots, kSlotsPage);
    StickerId(screen, screen->editor_slot) = -1;
    ResetDecal(Sticker(screen, screen->editor_slot));
    return;
  }
  if (state != kSaveDialogPage && state != kQuitDialogPage) {
    return;
  }
  screen->refresh = 1;
  screen->unknown_9720 = 1;
  if (state == kSaveDialogPage) {
    SaveAreaDecals(g, screen, screen->editor_page);
    StoreStickers(screen);
    CareerPickNext(g, SaveDataOf(0), true);  // The save's rank update
    std::memcpy(screen->save_copy, &SaveDataOf(0)->unknown_8, sizeof(screen->save_copy));
  }
  screen->state = kAreasPage;
  set_page(screen->pages, kAreasPage);
  StartTransition(screen->pages, kCloseDialog, kOpenAreas, kAreasPage);
  screen->stand_action = kStandAreas;
}

}  // namespace game

using game::TuningScreen;
using guest::At;

#define SBX_STICKER_EDITOR(address, body)                            \
  extern "C" REX_FUNC(sub_##address) {                               \
    REX_FUNC_PROLOGUE();                                             \
    if (!game::On()) {                                               \
      __imp__sub_##address(ctx, base);                               \
      return;                                                        \
    }                                                                \
    guest::Guest g(ctx, base);                                       \
    [[maybe_unused]] TuningScreen* screen = At<TuningScreen>(ctx.r3.u32); \
    body;                                                            \
  }

// r3 the screen throughout; r4 a sticker or a show flag, r5 a slot.
SBX_STICKER_EDITOR(821F55B8, ctx.r3.u64 = game::UpdateHold(g, &screen->solo_hold, game::kSoloHold))  // UpdateSoloHold
SBX_STICKER_EDITOR(821F5668, ctx.r3.u64 = game::UpdateHold(g, &screen->preview_hold, game::kPreviewHold))  // UpdatePreviewHold
SBX_STICKER_EDITOR(821F5718, ctx.r3.s64 = game::StepUnlockedSticker(screen, ctx.r4.s32, ctx.r5.s32))  // StepUnlockedSticker: r5 the steps
SBX_STICKER_EDITOR(821F6390, game::ShowSlotNode(g, screen, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32))  // ShowSlotNode: r6 the current slot
SBX_STICKER_EDITOR(821F6480, game::PlaceStickerNode(g, screen, ctx.r4.s32, ctx.r5.s32, At<game::TuningDecal>(ctx.r6.u32)))  // PlaceStickerNode: r6 the decal
SBX_STICKER_EDITOR(821F8720, game::ShowSlotImage(g, screen, ctx.r4.s32, ctx.r5.s32))  // ShowSlotImage
SBX_STICKER_EDITOR(821F8778, game::ShowStickerListImage(g, screen, ctx.r4.s32, ctx.r5.s32))  // ShowStickerListImage: r5 the list's index
SBX_STICKER_EDITOR(821F4FB0, game::RestoreAreaDecals(g, screen, ctx.r4.s32))  // RestoreAreaDecals: r4 the area
SBX_STICKER_EDITOR(821F5008, game::SaveAreaDecals(g, screen, ctx.r4.s32))  // SaveAreaDecals: r4 the area
SBX_STICKER_EDITOR(821F6240, game::SetStickerEditTexts(g, screen))  // SetStickerEditTexts
SBX_STICKER_EDITOR(821F5838, game::AnimateStickerOperate(g, screen, ctx.r4.u32 != 0))  // AnimateStickerOperate
SBX_STICKER_EDITOR(821F6D70, game::AnimateStickerSlots(g, screen, ctx.r4.u32 != 0))  // AnimateStickerSlots
SBX_STICKER_EDITOR(821F7088, game::AnimateStickerEditMenu(g, screen, ctx.r4.u32 != 0))  // AnimateStickerEditMenu
SBX_STICKER_EDITOR(821F8820, game::AnimateStickerAreas(g, screen, ctx.r4.u32 != 0))  // AnimateStickerAreas
SBX_STICKER_EDITOR(821F9B80, game::ShowStickerOrder(g, screen, ctx.r4.u32 != 0))  // ShowStickerOrder
SBX_STICKER_EDITOR(821F9CA0, game::ShowStickerPicker(g, screen, ctx.r4.u32 != 0))  // ShowStickerPicker
SBX_STICKER_EDITOR(821F5320, game::InputStickerView(g, screen))  // InputStickerView
SBX_STICKER_EDITOR(821F9E80, game::InputStickerAreas(g, screen))  // InputStickerAreas
SBX_STICKER_EDITOR(821F7370, game::InputStickerSlots(g, screen))  // InputStickerSlots
SBX_STICKER_EDITOR(821F7648, game::InputStickerOperate(g, screen))  // InputStickerOperate
SBX_STICKER_EDITOR(821F7928, game::InputStickerEdit(g, screen))  // InputStickerEdit
SBX_STICKER_EDITOR(821F7CC0, game::InputStickerMove(g, screen))  // InputStickerMove
SBX_STICKER_EDITOR(821F8048, game::InputStickerRotate(g, screen))  // InputStickerRotate
SBX_STICKER_EDITOR(821F82D0, game::InputStickerScale(g, screen))  // InputStickerScale
SBX_STICKER_EDITOR(821FA058, game::InputStickerOrder(g, screen))  // InputStickerOrder
SBX_STICKER_EDITOR(821FA3B0, game::InputStickerPicker(g, screen))  // InputStickerPicker
SBX_STICKER_EDITOR(821F6760, game::ResetStickerEditor(screen))  // ResetStickerEditor
SBX_STICKER_EDITOR(821F67E8, ctx.r3.u64 = guest::AddressOf(game::GarageDecal(screen, ctx.r4.s32, ctx.r5.s32)))  // GarageDecal: r4 the area, r5 the slot
SBX_STICKER_EDITOR(821F68B8, game::StoreStickers(screen))  // StoreStickers
SBX_STICKER_EDITOR(821F69E0, game::LoadStickers(g, screen))  // LoadStickers
SBX_STICKER_EDITOR(821F8548, game::OnStickerDialogYes(g, screen))  // OnStickerDialogYes
