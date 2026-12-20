// The vinyl editor: exterior item 6's two pages of three
// layers, their images, order, position, angle and scale. Its movie is movie 13.

#include <bit>
#include <cmath>
#include <cstring>

#include "base/float_convert.h"
#include "game/vinyl_editor.h"
#include "base/settings.h"
#include "game/car_makers.h"
#include "game/front_end_screens.h"
#include "game/garage_stage.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/stand_models.h"
#include "game/table_refs.h"
#include "game/tuning_pages.h"
#include "game/tuning_screen.h"
#include "game/type67_modes.h"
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
using base::TruncateToInt32;



// -1, 0 and the angle conversions, read from the image as the game reads them
// (a multiply by -1 keeps a NaN as it is, where a negation would flip its sign).
constexpr uint32_t kMinusOne = 0x82001BD8;
constexpr uint32_t kZero = 0x82000A24;
const float kRadiansPerDegree = std::bit_cast<float>(0x3C8EFA35u);
const float kDegreesPerRadian = std::bit_cast<float>(0x42652EE1u);

// The stand's commands for the editors' camera.
constexpr uint32_t kVinylPage0Camera = 40;
constexpr uint32_t kVinylPage1Camera = 41;
// The stand's decal update that ends the vinyl view (TuningScreen::stand_action).
constexpr int32_t kStandLeaveView = 8;
// The view page's camera animation (movie 13's named animation).
constexpr int32_t kViewAnimation = 241;

enum Action : uint32_t {
  kUp = 153,
  kDown = 154,
  kLeft = 155,
  kRight = 156,
  kBack = 158,
  kAccept = 159,
  kPreviewHold = 163,
  kHold = 164,  // Held, the pages wait.
  kCameraUp = 171,
  kCameraDown = 172,
  kZoomIn = 173,
  kZoomOut = 174,
  kUpAlt = 167,
  kDownAlt = 168,
  kLeftAlt = 169,
  kRightAlt = 170,
};

// Movie 13's named animations.
constexpr int32_t kOrderLeave = 238;
constexpr int32_t kLayerFilled = 224;  // The layer's row, when it holds an image.
constexpr int32_t kLayerEmpty = 234;

UiMovie* VinylMovie() {
  return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kVinylMovie)));
}

void Show(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}

void Hide(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}

uint32_t StandStage() { return At<StandScreens>(*At<u32_be>(kStandScreens))->holder.address; }

// The editor page's first layer (three per page).
uint32_t PageLayer(const TuningScreen* screen, int32_t layer) {
  return uint32_t(int32_t(screen->editor_page)) * 3 + uint32_t(layer);
}

// The vinyl images' movie 13 slots get their textures back after a swap: the
// entries a page's layer list shows (6 to 8 on page 0, 27 to 29 on page 1).
void BindPageLayerTextures(DecalImages* images, uint32_t page) {
  const int32_t first = page == 0 ? 6 : 27;
  for (int32_t k = 0; k < 3; k++) {
    BindVinylTexture(images, first + k, page);
  }
}

void SwapTextures(DecalImage* a, DecalImage* b) {
  const uint32_t header = a->texture_header;
  a->texture_header = uint32_t(b->texture_header);
  const uint32_t data = a->texture_data;
  a->texture_data = uint32_t(b->texture_data);
  b->texture_data = data;
  b->texture_header = header;
}

void FinishAndPlay(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0);
}

// The hold button held or just released: the page takes no input.
bool Holding(Guest& g, ActionMapperEntry* mapper) {
  return MapperReads(g, mapper, ActionMapperSlots::kHeld, kHold) ||
         MapperReads(g, mapper, ActionMapperSlots::kReleased, kHold);
}

// A node by its address, 0 included: the originals read and write a missing
// node's words at their offsets from address 0.
template <typename T>
T* NodeAt(T* node) {
  return reinterpret_cast<T*>(guest::Host(AddressOf(node)));
}

// The edited layer's node (19 to 21 on page 0, 22 to 24 on page 1); null on
// another page.
MovieNode* LayerNode(UiMovie* movie, const TuningScreen* screen) {
  int32_t first;
  if (screen->editor_page == 0) {
    first = 19;
  } else if (screen->editor_page == 1) {
    first = 22;
  } else {
    return nullptr;
  }
  return NodeAt(UiMovieFindNode(movie, -1, screen->editor_slot + first));
}

// The node turns and scales about its middle: the picture's half size.
void CenterPivot(MovieNode* node, const MoviePicture* picture) {
  const float kHalf = *At<f32_be>(0x82001BDC);  // 0.5
  node->pivot_x = TruncateToInt32(double(float(picture->width) * kHalf));
  node->pivot_y = TruncateToInt32(double(float(picture->height) * kHalf));
}

// The edited layer's node shows the decal's angle (MoveDecalAngle) or scale
// (MoveDecalScale); `first` is the node as first looked up.
void ShowDecalAngle(UiMovie* movie, TuningScreen* screen) {
  auto* first = reinterpret_cast<MoviePicture*>(LayerNode(movie, screen));
  if (first == nullptr) {
    return;
  }
  MovieNode* node = LayerNode(movie, screen);
  CenterPivot(node, first);
  node->rotation = float(screen->decal.angle);
}

void ShowDecalScale(UiMovie* movie, TuningScreen* screen) {
  auto* first = reinterpret_cast<MoviePicture*>(LayerNode(movie, screen));
  if (first == nullptr) {
    return;
  }
  MovieNode* node = LayerNode(movie, screen);
  const TuningLayout& layout = screen->layouts[screen->editor_page];
  node->scale_x = float(screen->decal.scale) * float(layout.size_scale);
  node->scale_y = float(screen->decal.scale) * float(layout.size_scale);
  CenterPivot(node, first);
}

// The decal's place in the layer's node: the layout's offset and scale, then
// the page's corner (read from the image: page 0 (824, 224), page 1 (712, 264)).
void ShowDecalPosition(UiMovie* movie, TuningScreen* screen) {
  static constexpr uint32_t kCorners[2][2] = {{0x8200C7AC, 0x8200C7A8}, {0x8200C7A4, 0x8200C7A0}};
  MovieNode* node = LayerNode(movie, screen);
  if (node == nullptr) {
    return;
  }
  const uint32_t page = uint32_t(int32_t(screen->editor_page));
  const TuningLayout& layout = screen->layouts[page];
  const auto place = [&](int32_t at, int32_t from, uint32_t corner) {
    return float(std::fma(double(float(at)), double(float(layout.position_scale)),
                          double(float(from)))) +
           float(*At<f32_be>(corner));
  };
  node->x = place(screen->decal.x, layout.x, kCorners[page][0]);
  node->y = place(screen->decal.y, layout.y, kCorners[page][1]);
}

// The position, angle and scale pages' movie side: the moves (up and down too
// when `vertical`) show the change; A, or
// B (which shows the decal put back), plays the page out, unless held.
void MoveDecalPage(Guest& g, TuningScreen* screen,
                   void (*show)(UiMovie* movie, TuningScreen* screen), bool vertical) {
  constexpr int32_t kPageLeave = 228;
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if ((vertical && (MapperReads(g, mapper, ActionMapperSlots::kFired, kUp) ||
                    MapperReads(g, mapper, ActionMapperSlots::kFired, kUpAlt) ||
                    MapperReads(g, mapper, ActionMapperSlots::kFired, kDown) ||
                    MapperReads(g, mapper, ActionMapperSlots::kFired, kDownAlt))) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kRight) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kRightAlt) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kLeft) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kLeftAlt)) {
    show(movie, screen);
    return;
  }
  if (!MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept) &&
      !MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    return;
  }
  if (Holding(g, mapper)) {
    return;
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    show(movie, screen);
  }
  FinishAndPlay(g, movie, kPageLeave);
}

// The garage car's decal for vinyl layer `layer` (0 to 5).
Decal* VinylDecal(TuningScreen* screen, int32_t layer) {
  return &reinterpret_cast<Car*>(TuningGarageCar(screen).car)->decals_96[layer];
}

}  // namespace

// TuningScreen::LoadPageLayouts (sub_822026E0): the two editors' layouts for
// the garage car.
void LoadPageLayouts(TuningScreen* screen) {
  const uint32_t car_id = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id;
  for (uint32_t k = 0; k < 2; k++) {
    // PageLayouts: by car id and editor (vinyl, sticker).
    std::memcpy(&screen->layouts[k], &tables::kPageLayouts[car_id * 2 + k], sizeof(TuningLayout));
  }
}

// TuningScreen::SwapLayerRecords (sub_821FB658): two of the page's saved
// layers swap places (through the caller's frame, as the game copies them).
void SwapLayerRecords(Guest& g, TuningScreen* screen, int32_t a, int32_t b) {
  guest::StackFrame frame(g.ctx, 144);
  uint32_t first;
  if (screen->editor_page == 0) {
    first = AddressOf(&screen->saved_vinyls[0]);
  } else if (screen->editor_page == 1) {
    first = AddressOf(&screen->saved_vinyls[3]);
  } else {
    return;
  }
  const uint32_t layer_a = first + uint32_t(a) * sizeof(TuningDecal);
  const uint32_t layer_b = first + uint32_t(b) * sizeof(TuningDecal);
  const uint32_t temp = frame.Local(80);
  renderer::Memcpy(g, temp, layer_a, uint32_t(sizeof(TuningDecal)));  // memcpy
  renderer::Memcpy(g, layer_a, layer_b, uint32_t(sizeof(TuningDecal)));
  renderer::Memcpy(g, layer_b, temp, uint32_t(sizeof(TuningDecal)));
}

// TuningScreen::ShowOrderNodes (sub_82201B18): the order page's three rows
// shown for the layers that hold an image.
void ShowOrderNodes(Guest& g, TuningScreen* screen) {
  UiMovie* movie = VinylMovie();
  int32_t first_node;
  if (screen->editor_page == 0) {
    first_node = 19;
  } else if (screen->editor_page == 1) {
    first_node = 22;
  } else {
    return;
  }
  for (int32_t k = 0; k < 3; k++) {
    if (screen->layer_order[k] == -1) {
      Hide(g, movie, -1, first_node + k);
    } else {
      Show(g, movie, -1, first_node + k);
    }
  }
}

// TuningScreen::LeaveVinylView (sub_821FFF50): the view page's A or B puts the
// car back and the camera on the page's preset.
void LeaveVinylView(Guest& g, TuningScreen* screen) {
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if (!MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept) &&
      !MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    return;
  }
  screen->stand_action = kStandLeaveView;
  game::FitSelectedCar(g, At<game::GarageStageHolder>(StandStage()), 0u, 0u);  // The selected car fitted to the stand
  UiMovieFinishNamed(g, movie, kViewAnimation);
  UiMoviePlayNamed(g, movie, kViewAnimation, 1, 0, 0, 0);
  if (screen->editor_page == 0) {
    GarageStageCommand(g, At<GarageStageHolder>(StandStage()), kVinylPage0Camera);  // GarageStage::Command
  } else if (screen->editor_page == 1) {
    GarageStageCommand(g, At<GarageStageHolder>(StandStage()), kVinylPage1Camera);
  }
}

// TuningScreen::InputVinylView (sub_82200D38): the free look at the car: A or B
// back to the page before, the stand's camera on the other buttons.
void InputVinylView(Guest& g, TuningScreen* screen) {
  constexpr int32_t kOpenPageBefore = 18;
  ActionMapperEntry* mapper = PlayerMapper();
  const auto camera = [&](uint32_t step) {
    GarageStageCameraCommand(g, At<GarageStageHolder>(StandStage()), step);  // GarageStage's camera step
  };
  const auto command = [&](uint32_t step) {
    GarageStageCommand(g, At<GarageStageHolder>(StandStage()), step);  // GarageStage::Command
  };
  if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept) ||
      MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    PlayMenuSound(g, 2);
    screen->refresh = 1;
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
    ResetCommandQueue(screen->pages, screen->state);
    QueueCommands(screen->pages, kOpenPageBefore, -1, screen->state);
    command(1);
    camera(20);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kPreviewHold)) {
    camera(4);
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kHold)) {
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
  LeaveVinylView(g, screen);
}

// TuningScreen::BindVinylTextures (sub_82201E28): on the vinyl item, every
// slot of movie 13 shows its entry's texture.
void BindVinylTextures(TuningScreen* screen) {
  if (screen->category != 5 || screen->item != 6) {
    return;
  }
  static constexpr int32_t kEntries[2][12] = {
      {0, 1, 2, 14, 15, 16, 17, 18, 19, 6, 7, 8},
      {21, 22, 23, 35, 36, 37, 38, 39, 40, 27, 28, 29},
  };
  for (uint32_t page = 0; page < 2; page++) {
    for (int32_t entry : kEntries[page]) {
      BindVinylTexture(&screen->decal_images, entry, page);
    }
  }
}

// TuningScreen::SwapOrderTextures (sub_82205D38): the order page's last move
// swaps its two rows' textures, and the page's layer list shows them.
void SwapOrderTextures(TuningScreen* screen) {
  int32_t first_row;
  uint32_t page;
  if (screen->editor_page == 0) {
    first_row = 5;
    page = 0;
  } else if (screen->editor_page == 1) {
    first_row = 26;
    page = 1;
  } else {
    return;
  }
  DecalImages& images = screen->decal_images;
  if (screen->order_move == 1 || screen->order_move == 2) {
    const int32_t lower = screen->order_slot + first_row + (screen->order_move == 1 ? 1 : 0);
    SwapTextures(Element<DecalImage>(AddressOf(images.images), uint32_t(lower + 1)),
                 Element<DecalImage>(AddressOf(images.images), uint32_t(lower)));
  }
  BindPageLayerTextures(&images, page);
}

// TuningScreen::MoveLayerOrder (sub_822001C8): the order page's movie side: B
// plays its way out unless another button is taking the input.
void MoveLayerOrder(Guest& g, TuningScreen*) {
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if (Holding(g, mapper)) {
    return;
  }
  for (uint32_t action : {kUp, kUpAlt, kDown, kDownAlt}) {
    if (MapperReads(g, mapper, ActionMapperSlots::kFired, action)) {
      return;
    }
  }
  if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept) ||
      !MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    return;
  }
  FinishAndPlay(g, movie, kOrderLeave);
}

// TuningScreen::MoveVinylImages (sub_82200940): the image picker's movie side:
// B closes the picker and plays the layer's row back in.
void MoveVinylImages(Guest& g, TuningScreen* screen) {
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  if (Holding(g, mapper)) {
    return;
  }
  for (uint32_t action : {kLeft, kLeftAlt, kRight, kRightAlt}) {
    if (MapperReads(g, mapper, ActionMapperSlots::kFired, action)) {
      return;
    }
  }
  if (!MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    return;
  }
  // The picker's two named animations on each page.
  if (screen->editor_page == 0) {
    UiMovieFinishNamed(g, movie, 167);
    UiMovieFinishNamed(g, movie, 166);
  } else if (screen->editor_page == 1) {
    UiMovieFinishNamed(g, movie, 162);
    UiMovieFinishNamed(g, movie, 161);
  }
  const int32_t id = *Element<i32_be>(AddressOf(screen->saved_vinyl_ids),
                                      PageLayer(screen, screen->editor_slot));
  FinishAndPlay(g, movie, id == -1 ? kLayerEmpty : kLayerFilled);
}

// TuningScreen::MoveVinylMenu (sub_821FD4E0): the vinyl menu's movie side: up
// and down slide the page list (named animations 16 and 17, and each page's
// from 6 on), A and B end them.
void MoveVinylMenu(Guest& g, TuningScreen* screen) {
  constexpr int32_t kSlideUp = 16;
  constexpr int32_t kSlideDown = 17;
  constexpr int32_t kFirstPage = 6;  // A page's own animation: kFirstPage + its page.
  constexpr int32_t kStandEditor = 5;
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_30728: set when the page step wrapped around; the list then jumps.
  const auto jump = [&] {
    UiMovieFinishNamed(g, movie, kSlideUp);
    UiMovieFinishNamed(g, movie, kSlideDown);
    MovieNode* list = NodeAt(UiMovieFindNode(movie, 3, 0));
    const float kPageHeight = *At<f32_be>(0x82001F88);  // 40
    list->y = float(int32_t(screen->editor_page)) * kPageHeight;
  };
  const auto slide = [&](int32_t previous) {
    UiMovieFinishNamed(g, movie, previous);
    const int32_t page = screen->editor_page + kFirstPage;
    UiMovieFinishNamed(g, movie, page);
    UiMoviePlayNamed(g, movie, page, 1, 0, 0, 0);
    UiMovieMoveNamedAnimation(movie, page, true);  // LoopNamed
  };
  if (MapperReads(g, mapper, ActionMapperSlots::kFired, kUp) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kUpAlt)) {
    if (screen->refresh == 0) {
      return;
    }
    if (screen->unknown_30728 != 0) {
      jump();
      slide(kFirstPage);
    } else {
      FinishAndPlay(g, movie, kSlideUp);
      slide(screen->editor_page + kFirstPage + 1);
    }
  } else if (MapperReads(g, mapper, ActionMapperSlots::kFired, kDown) ||
             MapperReads(g, mapper, ActionMapperSlots::kFired, kDownAlt)) {
    if (screen->refresh == 0) {
      return;
    }
    if (screen->unknown_30728 != 0) {
      jump();
      slide(int32_t(screen->editor_last_page) + kFirstPage);
    } else {
      FinishAndPlay(g, movie, kSlideDown);
      slide(screen->editor_page + kFirstPage - 1);
    }
  } else if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept)) {
    UiMovieFinishNamed(g, movie, kSlideUp);
    UiMovieFinishNamed(g, movie, kSlideDown);
    UiMovieFinishNamed(g, movie, screen->editor_page + kFirstPage);
    screen->stand_action = kStandEditor;
    game::FitSelectedCar(g, At<game::GarageStageHolder>(StandStage()), 0u, 0u);  // The selected car fitted to the stand
  } else if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    UiMovieFinishNamed(g, movie, kSlideUp);
    UiMovieFinishNamed(g, movie, kSlideDown);
    UiMovieFinishNamed(g, movie, screen->editor_page + kFirstPage);
  }
}

// TuningScreen::MoveLayerActions (sub_821FE370): the layer's action list's
// movie side (the actions' animations 49 to 52, the list's slides 59 and 60):
// up and down slide it, A and B end it (B plays the layer list back in).
void MoveLayerActions(Guest& g, TuningScreen* screen) {
  constexpr int32_t kSlideUp = 59;
  constexpr int32_t kSlideDown = 60;
  constexpr int32_t kFirstAction = 49;  // An action's own animation: kFirstAction + it.
  constexpr int32_t kLastAction = 52;
  constexpr int32_t kLayersBack = 222;
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  // unknown_30744: set when the action step wrapped around; the list then jumps.
  const auto jump = [&] {
    UiMovieFinishNamed(g, movie, kSlideUp);
    UiMovieFinishNamed(g, movie, kSlideDown);
    MovieNode* list = NodeAt(UiMovieFindNode(movie, 10, 0));
    const float kRowHeight = *At<f32_be>(0x82001F88);  // 40
    list->y = float(int32_t(screen->editor_operation)) * kRowHeight;
  };
  const auto slide = [&](int32_t previous) {
    UiMovieFinishNamed(g, movie, previous);
    const int32_t action = screen->editor_operation + kFirstAction;
    UiMovieFinishNamed(g, movie, action);
    UiMoviePlayNamed(g, movie, action, 1, 0, 0, 0);
    UiMovieMoveNamedAnimation(movie, action, true);  // LoopNamed
  };
  const auto finish_all = [&] {
    UiMovieFinishNamed(g, movie, kSlideDown);
    UiMovieFinishNamed(g, movie, kSlideDown);
    for (int32_t action = kFirstAction; action <= kLastAction; action++) {
      UiMovieFinishNamed(g, movie, action);
    }
  };
  if (MapperReads(g, mapper, ActionMapperSlots::kFired, kUp) ||
      MapperReads(g, mapper, ActionMapperSlots::kFired, kUpAlt)) {
    if (screen->refresh == 0) {
      return;
    }
    if (screen->unknown_30744 != 0) {
      jump();
      slide(kFirstAction);
    } else {
      FinishAndPlay(g, movie, kSlideUp);
      slide(screen->editor_operation + kFirstAction + 1);
    }
  } else if (MapperReads(g, mapper, ActionMapperSlots::kFired, kDown) ||
             MapperReads(g, mapper, ActionMapperSlots::kFired, kDownAlt)) {
    if (screen->refresh == 0) {
      return;
    }
    if (screen->unknown_30744 != 0) {
      jump();
      slide(kLastAction);
    } else {
      FinishAndPlay(g, movie, kSlideDown);
      slide(screen->editor_operation + kFirstAction - 1);
    }
  } else if (Holding(g, mapper)) {
  } else if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kAccept)) {
    finish_all();
  } else if (MapperReads(g, mapper, ActionMapperSlots::kPressed, kBack)) {
    finish_all();
    FinishAndPlay(g, movie, kLayersBack);
  }
}

// TuningScreen::MoveDecalPosition, MoveDecalAngle and MoveDecalScale
// (sub_821FEFF0, sub_821FF608, sub_821FFA30): the position, angle and scale
// pages' movie side.
void MoveDecalPosition(Guest& g, TuningScreen* screen) {
  MoveDecalPage(g, screen, ShowDecalPosition, true);
}
void MoveDecalAngle(Guest& g, TuningScreen* screen) { MoveDecalPage(g, screen, ShowDecalAngle, false); }
void MoveDecalScale(Guest& g, TuningScreen* screen) { MoveDecalPage(g, screen, ShowDecalScale, false); }

// TuningScreen::StoreVinyls (sub_82202008): the six layers written to the
// garage car's vinyl decals.
void StoreVinyls(TuningScreen* screen) {
  const float minus_one = *At<f32_be>(kMinusOne);
  for (int32_t layer = 0; layer < TuningScreen::kVinyls; layer++) {
    const TuningDecal& from = screen->vinyls[layer];
    Decal* decal = VinylDecal(screen, layer);
    decal->image = int32_t(screen->vinyl_ids[layer]);
    decal->unknown_8[0] = float(int32_t(from.x));
    decal->unknown_8[1] = float(int32_t(from.y));
    decal->unknown_8[2] = from.angle * kRadiansPerDegree;
    // A flipped layer's first scale is negative.
    const float scale = from.scale;
    decal->scale[0] = from.flip != 0 ? scale * minus_one : scale;
    decal->scale[1] = from.scale;
  }
}

// TuningScreen::LoadVinyls (sub_82202190): the six layers read from the garage
// car's vinyl decals, and the saved copies made of them.
void LoadVinyls(Guest& g, TuningScreen* screen) {
  const float zero = *At<f32_be>(kZero);
  for (int32_t layer = 0; layer < TuningScreen::kVinyls; layer++) {
    const Decal* decal = VinylDecal(screen, layer);
    TuningDecal& to = screen->vinyls[layer];
    screen->vinyl_ids[layer] = int32_t(decal->image);
    to.x = TruncateToInt32(double(float(decal->unknown_8[0])));
    to.y = TruncateToInt32(double(float(decal->unknown_8[1])));
    to.angle = decal->unknown_8[2] * kDegreesPerRadian;
    to.flip = decal->scale[0] < zero ? 1 : 0;
    to.scale = decal->scale[1];
  }
  for (int32_t layer = 0; layer < TuningScreen::kVinyls; layer++) {
    screen->saved_vinyl_ids[layer] = int32_t(screen->vinyl_ids[layer]);
  }
  for (int32_t layer = 0; layer < TuningScreen::kVinyls; layer++) {
    renderer::Memcpy(g, AddressOf(&screen->saved_vinyls[layer]), AddressOf(&screen->vinyls[layer]),
           uint32_t(sizeof(TuningDecal)));  // memcpy
  }
}

namespace {

// The editor's pages (TuningScreen::state and the command queue's pages).
struct VinylPage {
  static constexpr int32_t kPages = 23;      // The vinyl menu: page 0 or 1.
  static constexpr int32_t kLayers = 24;     // The page's three layers.
  static constexpr int32_t kActions = 25;    // A layer's actions.
  static constexpr int32_t kEdit = 26;       // A layer's edit list.
  static constexpr int32_t kOrder = 27;      // The layer order.
  static constexpr int32_t kImages = 28;     // The image picker.
  static constexpr int32_t kPosition = 29;
  static constexpr int32_t kAngle = 30;
  static constexpr int32_t kScale = 31;
  static constexpr int32_t kView = 34;       // The free look at the car.
  static constexpr int32_t kLeave = 61;      // Back to the exterior items (LeaveEditor).
};

// The command queue's movie steps.
constexpr int32_t kOpenLayers = 16;
constexpr int32_t kOpenPageBefore = 18;

// The position page's bounds by page, the angle and scale steps and limits
// (read from the image).
constexpr uint32_t kLayerBounds = 0x8200C568;
constexpr uint32_t kAngleStep = 0x82000A20;     // 1
constexpr uint32_t kLastAngle = 0x8200C274;     // 359
constexpr uint32_t kScaleStep = 0x820021EC;     // 0.01
constexpr uint32_t kSmallestScale = 0x82001F94;  // 0.1
constexpr uint32_t kLargestScale = 0x820021A8;   // 2
// The fade out when the editor is left (its passes).
constexpr uint32_t kLeaveFadePasses = 0x82001BE8;
// Ticks counted after a page's images loaded, before their textures are kept
// (a global).
constexpr uint32_t kKeepTicks = 0x826C7F4C;

float ImageFloat(uint32_t address) { return *At<f32_be>(address); }

bool Fired(Guest& g, ActionMapperEntry* mapper, uint32_t action, uint32_t alternate) {
  return MapperReads(g, mapper, ActionMapperSlots::kFired, action) ||
         MapperReads(g, mapper, ActionMapperSlots::kFired, alternate);
}

bool Pressed(Guest& g, ActionMapperEntry* mapper, uint32_t action) {
  return MapperReads(g, mapper, ActionMapperSlots::kPressed, action);
}

// The hold button: held, only the edited layer shows; released, all of them.
void UpdateLayerHold(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper) {
  if (MapperReads(g, mapper, ActionMapperSlots::kHeld, kHold)) {
    game::HighlightSelectedLayer(g, screen, 0u);  // TuningScreen::HighlightSelectedLayer
  } else if (MapperReads(g, mapper, ActionMapperSlots::kReleased, kHold)) {
    game::HighlightSelectedLayer(g, screen, 1u);
  }
}

// The screen goes back to the page in its history, with nothing queued.
void BackToPageBefore(TuningScreen* screen) {
  screen->refresh = 1;
  screen->history_depth = uint8_t(screen->history_depth - 1);
  screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
  ResetCommandQueue(screen->pages, screen->state);
}

// The position, angle and scale pages' A (keep the decal) and B (put the
// backup back), not while the hold button is down: both back to the layer.
void LeaveVinylDecalPage(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper) {
  if (Pressed(g, mapper, kAccept) && !Holding(g, mapper)) {
    PlayMenuSound(g, 0);
    BackToPageBefore(screen);
  } else if (Pressed(g, mapper, kBack) && !Holding(g, mapper)) {
    PlayMenuSound(g, 2);
    BackToPageBefore(screen);
    renderer::Memcpy(g, AddressOf(&screen->decal), AddressOf(&screen->vinyl_backup),
           uint32_t(sizeof(TuningDecal)));  // memcpy
  } else {
    return;
  }
  QueueCommands(screen->pages, kOpenPageBefore, -1, screen->state);
}

// The page's six textures kept aside: its layers' entries and their list rows
// (entries 0 to 2 and 6 to 8 into kept 0 to 5 on page 0; 21 to 23 and 27 to 29
// into kept 15 to 20 on page 1).
constexpr int32_t kPageEntries[2][6] = {{0, 1, 2, 6, 7, 8}, {21, 22, 23, 27, 28, 29}};
constexpr int32_t kPageFirstKept[2] = {0, 15};

void KeepPageTextures(DecalImages* images, uint32_t page) {
  for (int32_t k = 0; k < 6; k++) {
    KeptTexture& kept = images->kept[kPageFirstKept[page] + k];
    const DecalImage& image = images->images[kPageEntries[page][k]];
    kept.header = uint32_t(image.texture_header);
    kept.data = uint32_t(image.texture_data);
  }
}

// A node's child, through a missing node too (the originals read guest
// address 0's words there).
MovieNode* ChildOf(MovieNode* node, uint32_t index) {
  return NodeAt(Child(reinterpret_cast<MovieGroup*>(NodeAt(node)), index));
}

// Page 0 or 1, or none.
bool VinylPageOf(const TuningScreen* screen, uint32_t* page) {
  if (screen->editor_page == 0) {
    *page = 0;
  } else if (screen->editor_page == 1) {
    *page = 1;
  } else {
    return false;
  }
  return true;
}

}  // namespace

// TuningScreen::InputDecalPosition (sub_82204850): the pad moves the layer's
// decal a unit, kept inside the page's bounds.
void InputDecalPosition(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  UpdateLayerHold(g, screen, mapper);
  TuningDecal& decal = screen->decal;
  const auto bounds = [&] {
    return Element<TuningDecalBounds>(kLayerBounds, uint32_t(int32_t(screen->editor_page)));
  };
  if (Fired(g, mapper, kUp, kUpAlt)) {
    screen->refresh = 1;
    decal.y = decal.y - 1;
    if (decal.y < bounds()->y_min) {
      decal.y = int32_t(bounds()->y_min);
    }
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    screen->refresh = 1;
    decal.y = decal.y + 1;
    if (decal.y > bounds()->y_max) {
      decal.y = int32_t(bounds()->y_max);
    }
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    screen->refresh = 1;
    decal.x = decal.x - 1;
    if (decal.x < bounds()->x_min) {
      decal.x = int32_t(bounds()->x_min);
    }
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    screen->refresh = 1;
    decal.x = decal.x + 1;
    if (decal.x > bounds()->x_max) {
      decal.x = int32_t(bounds()->x_max);
    }
  } else {
    LeaveVinylDecalPage(g, screen, mapper);
  }
  MoveDecalPosition(g, screen);
}

// TuningScreen::InputDecalAngle (sub_82204D48): left and right turn the decal
// a degree, wrapping between 0 and 359.
void InputDecalAngle(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  UpdateLayerHold(g, screen, mapper);
  f32_be& angle = screen->decal.angle;
  if (Fired(g, mapper, kLeft, kLeftAlt)) {
    screen->refresh = 1;
    angle = angle - ImageFloat(kAngleStep);
    if (angle < ImageFloat(kZero)) {
      angle = ImageFloat(kLastAngle);
    }
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    screen->refresh = 1;
    angle = angle + ImageFloat(kAngleStep);
    if (angle > ImageFloat(kLastAngle)) {
      angle = ImageFloat(kZero);
    }
  } else {
    LeaveVinylDecalPage(g, screen, mapper);
  }
  MoveDecalAngle(g, screen);
}

// TuningScreen::InputDecalScale (sub_82205120): left and right scale the decal
// by 0.01 between 0.1 and 2.
void InputDecalScale(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  UpdateLayerHold(g, screen, mapper);
  f32_be& scale = screen->decal.scale;
  if (Fired(g, mapper, kLeft, kLeftAlt)) {
    screen->refresh = 1;
    scale = scale - ImageFloat(kScaleStep);
    if (scale < ImageFloat(kSmallestScale)) {
      scale = ImageFloat(kSmallestScale);
    }
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    screen->refresh = 1;
    scale = scale + ImageFloat(kScaleStep);
    if (scale > ImageFloat(kLargestScale)) {
      scale = ImageFloat(kLargestScale);
    }
  } else {
    LeaveVinylDecalPage(g, screen, mapper);
  }
  MoveDecalScale(g, screen);
}

// TuningScreen::InputVinylPages (sub_82202970): the vinyl menu: up and down
// pick page 0 or 1 (wrapping), A opens its layers, B stores the layers to the
// car and leaves the editor. While a page's images settle, nothing is read.
void InputVinylPages(Guest& g, TuningScreen* screen) {
  ActionMapperEntry* mapper = PlayerMapper();
  DecalImages* images = &screen->decal_images;
  // unknown_8852: set when the page's images have loaded; three ticks later
  // the textures kept before are freed and the new ones kept.
  if (images->unknown_8852 != 0) {
    u32_be& ticks = *At<u32_be>(kKeepTicks);
    ticks = ticks + 1;
    if (ticks == 3) {
      uint32_t page;
      if (VinylPageOf(screen, &page)) {
        for (int32_t k = 0; k < 6; k++) {
          DecalImagesFreeKept(g, images, kPageFirstKept[page] + k);
        }
        KeepPageTextures(images, page);
      }
      images->unknown_8852 = 0;
      ticks = 0;
    }
  }
  if (images->unknown_8852 == 0) {
    if (Fired(g, mapper, kUp, kUpAlt)) {
      PlayMenuSound(g, 4);
      screen->refresh = 1;
      screen->editor_page = screen->editor_page - 1;
      // unknown_30728: the step wrapped around.
      if (screen->editor_page >= 0) {
        screen->unknown_30728 = 0;
      } else {
        screen->editor_page = int32_t(screen->editor_last_page);
        screen->unknown_30728 = 1;
      }
    } else if (Fired(g, mapper, kDown, kDownAlt)) {
      PlayMenuSound(g, 4);
      screen->refresh = 1;
      screen->editor_page = screen->editor_page + 1;
      if (int32_t(screen->editor_last_page) >= screen->editor_page) {
        screen->unknown_30728 = 0;
      } else {
        screen->editor_page = 0;
        screen->unknown_30728 = 1;
      }
    } else if (Pressed(g, mapper, kAccept)) {
      PlayMenuSound(g, 0);
      SetLastImage(screen);
      // The page's layers saved to put back on B (the game copies only the
      // first two of the three).
      for (uint32_t k = 0; k < 2; k++) {
        const uint32_t layer = PageLayer(screen, int32_t(k));
        *Element<i32_be>(AddressOf(screen->saved_vinyl_ids), layer) =
            int32_t(*Element<i32_be>(AddressOf(screen->vinyl_ids), layer));
        renderer::Memcpy(g, AddressOf(Element<TuningDecal>(AddressOf(screen->saved_vinyls), layer)),
               AddressOf(Element<TuningDecal>(AddressOf(screen->vinyls), layer)),
               uint32_t(sizeof(TuningDecal)));  // memcpy
      }
      screen->editor_slot = 0;
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      screen->unknown_30736 = 3;
      *Element<i32_be>(AddressOf(screen->history), screen->history_depth) = VinylPage::kPages;
      screen->history_depth = uint8_t(screen->history_depth + 1);
      screen->state = VinylPage::kLayers;
      ResetCommandQueue(screen->pages, VinylPage::kLayers);
      uint32_t page;
      if (VinylPageOf(screen, &page)) {
        KeepPageTextures(images, page);
      }
      QueueCommands(screen->pages, kOpenLayers, -1, screen->state);
    } else if (Pressed(g, mapper, kBack)) {
      PlayMenuSound(g, 2);
      screen->state = VinylPage::kLeave;
      ResetCommandQueue(screen->pages, VinylPage::kLeave);
      screen->pages->pending_after = -1;
      StoreVinyls(screen);
      ScreenFadesFadeOut(*At<i32_be>(kLeaveFadePasses), 0, 0, 0, 0);
    }
  }
  MoveVinylMenu(g, screen);
}

// TuningScreen::MoveVinylLayers (sub_821FDC60): the layer list's movie side:
// a move highlights the row the cursor is on (the three layers, then the two
// buttons); A on a layer plays its opening.
void MoveVinylLayers(Guest& g, TuningScreen* screen) {
  // Movie 13's named animations: by page, the three layer rows' highlights,
  // a layer opening and the buttons' row; the two buttons' highlights and
  // their row off.
  constexpr int32_t kLayerRows[2] = {195, 169};
  constexpr int32_t kLayerOpens[2] = {198, 172};
  constexpr int32_t kButtonRows[2] = {213, 189};
  constexpr int32_t kFirstButton = 44;
  constexpr int32_t kButtonsOff = 46;
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  const auto page = [&] { return screen->editor_page == 0 ? 0 : 1; };
  const auto finish_layers = [&] {
    for (int32_t k = 0; k < 3; k++) {
      UiMovieFinishNamed(g, movie, kLayerRows[page()] + k);
    }
  };
  const auto play_looped = [&](int32_t named) {
    FinishAndPlay(g, movie, named);
    UiMovieMoveNamedAnimation(movie, named, true);  // LoopNamed
  };
  bool moved = false;
  for (uint32_t action : {kUp, kUpAlt, kDown, kDownAlt, kRight, kRightAlt, kLeft, kLeftAlt, kBack}) {
    if (MapperReads(g, mapper, ActionMapperSlots::kFired, action)) {
      moved = true;
      break;
    }
  }
  if (moved) {
    if (screen->refresh == 0) {
      return;
    }
    const uint32_t row = uint32_t(int32_t(screen->editor_slot));
    if (row <= 2) {
      play_looped(kLayerRows[page()] + int32_t(row));
      UiMovieFinishNamed(g, movie, kFirstButton);
      UiMovieFinishNamed(g, movie, kFirstButton + 1);
      UiMovieFinishNamed(g, movie, kButtonsOff);
      UiMoviePlayNamed(g, movie, kButtonsOff, 1, 0, 0, 0);
    } else if (row <= 4) {
      finish_layers();
      FinishAndPlay(g, movie, kButtonRows[page()]);
      play_looped(kFirstButton + int32_t(row) - 3);
    }
    return;
  }
  if (Pressed(g, mapper, kAccept)) {
    if (screen->editor_slot >= 0 && screen->editor_slot <= 2) {
      finish_layers();
      UiMoviePlayNamed(g, movie, kLayerOpens[page()] + screen->editor_slot, 1, 0, 0, 0);
    }
    return;
  }
  Pressed(g, mapper, kBack);  // Read, and not used.
}

// TuningScreen::MoveLayerEdit (sub_821FE8A0): the layer's edit list's movie
// side: up and down slide the list (jumping when the row wrapped) and
// highlight the row; A on the buttons plays theirs, B puts the list back. The
// layer's node then shows the decal flipped or not.
void MoveLayerEdit(Guest& g, TuningScreen* screen) {
  // Movie 13's named animations: the list's slides, its rows' highlights
  // (130 to 134, the buttons 136 and 137) and the buttons' A.
  constexpr int32_t kSlideUp = 102;
  constexpr int32_t kSlideDown = 103;
  constexpr int32_t kFirstRow = 130;
  constexpr int32_t kButtonRows[2] = {136, 137};
  constexpr int32_t kButtonAccepts[2] = {235, 226};
  // The list's place (its y): the first row at the top, the last, put back.
  constexpr uint32_t kListTop = kZero;
  constexpr uint32_t kListBottom = 0x82008178;  // 160
  constexpr uint32_t kListBack = 0x8200275C;    // 200
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  const auto place_list = [&](uint32_t y) {
    ChildOf(UiMovieFindNode(movie, 11, 1), 0)->y = *At<f32_be>(y);
  };
  const auto play_looped = [&](int32_t named) {
    UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0);
    UiMovieMoveNamedAnimation(movie, named, true);  // LoopNamed
  };
  // The rows' highlights restarted on the row (or button) the cursor is on.
  const auto highlight_row = [&] {
    for (int32_t row = kFirstRow; row <= kFirstRow + 4; row++) {
      UiMovieFinishNamed(g, movie, row);
    }
    UiMovieFinishNamed(g, movie, kButtonRows[0]);
    UiMovieFinishNamed(g, movie, kButtonRows[1]);
    const uint32_t row = uint32_t(int32_t(screen->edit_row));
    if (row < 5) {
      play_looped(kFirstRow + int32_t(row));
    } else if (row < 7) {
      play_looped(kButtonRows[row - 5]);
    }
  };
  bool moved = false;
  for (uint32_t action : {kUp, kUpAlt, kDown, kDownAlt, kRight, kRightAlt, kLeft, kLeftAlt, kBack}) {
    if (MapperReads(g, mapper, ActionMapperSlots::kFired, action)) {
      moved = true;
      break;
    }
  }
  if (moved) {
    if (screen->refresh != 0) {
      const int32_t row = screen->edit_row;
      if (row < 0 || row > 4) {
        UiMovieFinishNamed(g, movie, kSlideUp);
        UiMovieFinishNamed(g, movie, kSlideDown);
        place_list(kListBack);
      } else if (Fired(g, mapper, kUp, kUpAlt)) {
        if (screen->edit_row == 4) {
          place_list(kListBottom);
        } else {
          FinishAndPlay(g, movie, kSlideUp);
        }
      } else if (Fired(g, mapper, kDown, kDownAlt)) {
        if (screen->edit_row == 0) {
          place_list(kListTop);
        } else {
          FinishAndPlay(g, movie, kSlideDown);
        }
      }
      highlight_row();
    }
  } else if (Holding(g, mapper)) {
  } else if (Pressed(g, mapper, kAccept)) {
    if (screen->edit_row == 5 || screen->edit_row == 6) {
      FinishAndPlay(g, movie, kButtonAccepts[screen->edit_row - 5]);
    }
  } else if (Pressed(g, mapper, kBack)) {
    place_list(kListBack);
    for (int32_t row = kFirstRow; row <= kFirstRow + 4; row++) {
      UiMovieFinishNamed(g, movie, row);
    }
    UiMovieFinishNamed(g, movie, kButtonRows[0]);
    UiMovieFinishNamed(g, movie, kButtonRows[1]);
    if (screen->edit_row == 5 || screen->edit_row == 6) {
      play_looped(kButtonRows[screen->edit_row - 5]);
    }
  }
  auto* layer = reinterpret_cast<MoviePicture*>(LayerNode(movie, screen));
  if (layer != nullptr) {
    layer->flip_x = screen->decal.flip != 0 ? 1 : 0;
  }
}

namespace {

// The editor goes on to `page` (`from` into the history), queueing
// `command`.
void OpenPage(TuningScreen* screen, int32_t from, int32_t page, int32_t command) {
  *Element<i32_be>(AddressOf(screen->history), screen->history_depth) = from;
  screen->history_depth = uint8_t(screen->history_depth + 1);
  screen->state = page;
  ResetCommandQueue(screen->pages, page);
  QueueCommands(screen->pages, command, -1, screen->state);
}

// Ticks counted while an empty layer's image picker loads (a global, 0 when
// none is opening).
constexpr uint32_t kPickerTicks = 0x826C7F60;
// The layer list's two buttons (rows 3 and 4) and their dialogs' pages.
constexpr int32_t kFirstButtonRow = 3;
constexpr int32_t kLastButtonRow = 4;
constexpr int32_t kButtonDialogs[2] = {35, 36};
// The command queue's steps out of the layer list.
constexpr int32_t kOpenActions = 17;
constexpr int32_t kOpenImages = 22;
constexpr int32_t kOpenDialog = 30;

// A movie texture slot's texture word.
u32_be& TextureSlot(UiMovie* movie, uint32_t slot) {
  return At<MovieTexture>(*Element<u32_be>(movie->textures.data, slot))->texture;
}

// An empty layer's image picker: the list's nine entries (12 to 20 on page 0,
// 33 to 41 on page 1) freed and loaded from four before the picked image.
void LoadPickerWindow(Guest& g, TuningScreen* screen) {
  DecalImages* images = &screen->decal_images;
  if (screen->editor_page == 0) {
    for (int32_t k = 0; k < 9; k++) {
      DecalImagesFreeTexture(g, images, 12 + k);
    }
    const int32_t first = WrapOnce(WrapOnce(int32_t(screen->picked_image) - 4, 5), 5) + 162;
    DecalImagesLoadWindow(g, images, first, 12, 9, 0);
  } else if (screen->editor_page == 1) {
    for (int32_t k = 0; k < 9; k++) {
      DecalImagesFreeTexture(g, images, 33 + k);
    }
    const int32_t first = WrapOnce(int32_t(screen->picked_image) - 4, 194) + 188;
    DecalImagesLoadWindow(g, images, first, 33, 9, 1);
  }
}

// The picker's images loaded: the layer's row shows the picked image (entry 16
// or 37) and the picker opens.
void OpenPicker(TuningScreen* screen, u32_be& ticks, int32_t from) {
  UiMovie* movie = VinylMovie();
  const DecalImages& images = screen->decal_images;
  if (screen->editor_page == 0) {
    TextureSlot(movie, uint32_t(screen->editor_slot + 191)) =
        uint32_t(images.images[16].texture_header);
  } else if (screen->editor_page == 1) {
    TextureSlot(movie, uint32_t(screen->editor_slot + 194)) =
        uint32_t(images.images[37].texture_header);
  }
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  ticks = 0;
  OpenPage(screen, from, VinylPage::kImages, kOpenImages);
}

// The image picker opening (`ticks` counted on, a global): at three the list's
// window loads; past it, once every image has loaded, the picker opens.
void TickPickerOpening(Guest& g, TuningScreen* screen, u32_be& ticks, int32_t from) {
  const int32_t count = int32_t(ticks);
  if (count == 3) {
    LoadPickerWindow(g, screen);
  } else if (count > 3 && DecalImagesAllLoaded(&screen->decal_images)) {
    OpenPicker(screen, ticks, from);
  }
}

// The page's list of images (movie 13 slots 168 to 173 on page 0, 160 to 165
// on page 1) back to the page's placeholder while the picker loads.
void RestoreListTextures(TuningScreen* screen) {
  constexpr uint32_t kListSlots[2] = {168, 160};
  uint32_t page;
  if (VinylPageOf(screen, &page)) {
    for (uint32_t k = 0; k < 6; k++) {
      RestoreMovieTexture(&screen->decal_images, page, kListSlots[page] + k);
    }
  }
}

}  // namespace

// TuningScreen::InputVinylLayers (sub_82206AE0): the page's layer list: up and
// down step through the three layers and the two buttons, left and right
// between the buttons; A on a layer with an image opens its actions, on an
// empty one starts loading the image picker (it opens three ticks on, once
// every image has loaded); A on a button opens its dialog; B goes to the last
// button.
void InputVinylLayers(Guest& g, TuningScreen* screen) {
  // Movie 13's named animations by page: the three layer rows, a layer opening.
  constexpr int32_t kLayerRows[2] = {195, 169};
  constexpr int32_t kLayerOpens[2] = {198, 172};
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  u32_be& picker_ticks = *At<u32_be>(kPickerTicks);
  // unknown_30736: the button the cursor goes to from the layers.
  i32_be& row = screen->editor_slot;
  const auto step_buttons = [&](int32_t step) {
    if (row != kFirstButtonRow && row != kLastButtonRow) {
      return;
    }
    PlayMenuSound(g, 4);
    screen->refresh = 1;
    row = row + step;
    if (row > kLastButtonRow) {
      row = kFirstButtonRow;
    } else if (row < kFirstButtonRow) {
      row = kLastButtonRow;
    }
    screen->unknown_30736 = int32_t(row);
  };
  if (picker_ticks == 0) {
    if (Fired(g, mapper, kUp, kUpAlt)) {
      PlayMenuSound(g, 4);
      if (row == 0) {
        row = int32_t(screen->unknown_30736);
        screen->refresh = 1;
      } else if (row > 0 && row < 3) {
        row = row - 1;
        screen->refresh = 1;
      } else if (row == kFirstButtonRow || row == kLastButtonRow) {
        row = 2;
        screen->refresh = 1;
      }
    } else if (Fired(g, mapper, kDown, kDownAlt)) {
      PlayMenuSound(g, 4);
      if (row == 2) {
        row = int32_t(screen->unknown_30736);
        screen->refresh = 1;
      } else if (row >= 0 && row < 2) {
        row = row + 1;
        screen->refresh = 1;
      } else if (row == kFirstButtonRow || row == kLastButtonRow) {
        row = 0;
        screen->refresh = 1;
      }
    } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
      step_buttons(-1);
    } else if (Fired(g, mapper, kRight, kRightAlt)) {
      step_buttons(1);
    } else if (Pressed(g, mapper, kAccept)) {
      PlayMenuSound(g, 0);
      const int32_t slot = row;
      screen->refresh = 1;
      screen->unknown_9716 = 1;
      if (slot >= 0 && slot <= 2) {
        const int32_t page = screen->editor_page;
        const int32_t id = *Element<i32_be>(AddressOf(screen->saved_vinyl_ids),
                                            uint32_t(page * 3 + slot));
        if (id == -1) {
          screen->picked_image = 0;
          picker_ticks = 1;
          const uint32_t shown = page == 0 ? 0 : 1;
          for (int32_t k = 0; k < 3; k++) {
            UiMovieFinishNamed(g, movie, kLayerRows[shown] + k);
          }
          UiMoviePlayNamed(g, movie, kLayerOpens[shown] + screen->editor_slot, 1, 0, 0, 0);
          RestoreListTextures(screen);
        } else {
          screen->editor_operation = 0;
          OpenPage(screen, VinylPage::kLayers, VinylPage::kActions, kOpenActions);
        }
      } else if (slot == kFirstButtonRow || slot == kLastButtonRow) {
        // unknown_30772 and unknown_30776: the two dialogs' rows.
        if (slot == kFirstButtonRow) {
          screen->unknown_30772[0] = 0;
        } else {
          screen->unknown_30772[1] = 0;
        }
        OpenPage(screen, VinylPage::kLayers, kButtonDialogs[slot - kFirstButtonRow], kOpenDialog);
      }
    } else if (Pressed(g, mapper, kBack)) {
      PlayMenuSound(g, 2);
      screen->unknown_30736 = kLastButtonRow;
      row = kLastButtonRow;
      screen->refresh = 1;
    }
    if (picker_ticks == 0) {
      MoveVinylLayers(g, screen);
      return;
    }
  }
  // The picker opening.
  picker_ticks = picker_ticks + 1;
  TickPickerOpening(g, screen, picker_ticks, VinylPage::kLayers);
  if (picker_ticks == 0) {
    MoveVinylLayers(g, screen);
  }
}

// TuningScreen::InputLayerActions (sub_82207538): a layer's four actions: up
// and down step (wrapping), A edits the layer, orders the page's layers,
// picks another image (the picker opens once its images load) or opens the
// remove dialog; B goes back to the layers.
void InputLayerActions(Guest& g, TuningScreen* screen) {
  // Movie 13's named animations: the list's slide down and the actions' rows.
  constexpr int32_t kSlideDown = 60;
  constexpr int32_t kFirstAction = 49;
  constexpr int32_t kLastAction = 52;
  enum Operation : int32_t { kEdit, kOrder, kImage, kRemove };
  // The command queue's steps out of the actions.
  constexpr int32_t kOpenEdit = 18;
  constexpr int32_t kOpenOrder = 19;
  constexpr int32_t kRemoveDialog = 37;
  constexpr int32_t kBackToLayers = 16;
  // Ticks counted while the picker loads its images (a global, 0 when none is
  // opening).
  u32_be& picker_ticks = *At<u32_be>(0x826C7F64);
  ActionMapperEntry* mapper = PlayerMapper();
  UiMovie* movie = VinylMovie();
  UpdateLayerHold(g, screen, mapper);
  i32_be& operation = screen->editor_operation;
  if (picker_ticks == 0) {
    if (Fired(g, mapper, kUp, kUpAlt)) {
      PlayMenuSound(g, 4);
      screen->refresh = 1;
      operation = operation - 1;
      // unknown_30744: the step wrapped around.
      if (operation >= 0) {
        screen->unknown_30744 = 0;
      } else {
        operation = kRemove;
        screen->unknown_30744 = 1;
      }
    } else if (Fired(g, mapper, kDown, kDownAlt)) {
      PlayMenuSound(g, 4);
      screen->refresh = 1;
      operation = operation + 1;
      if (operation <= kRemove) {
        screen->unknown_30744 = 0;
      } else {
        operation = kEdit;
        screen->unknown_30744 = 1;
      }
    } else if (Holding(g, mapper)) {
    } else if (Pressed(g, mapper, kAccept)) {
      PlayMenuSound(g, 0);
      UiMovieFinishNamed(g, movie, kSlideDown);
      UiMovieFinishNamed(g, movie, kSlideDown);
      for (int32_t action = kFirstAction; action <= kLastAction; action++) {
        UiMovieFinishNamed(g, movie, action);
      }
      const uint32_t layer = PageLayer(screen, screen->editor_slot);
      switch (uint32_t(int32_t(operation))) {
        case kEdit:
          renderer::Memcpy(g, AddressOf(&screen->decal),
                 AddressOf(Element<TuningDecal>(AddressOf(screen->saved_vinyls), layer)),
                 uint32_t(sizeof(TuningDecal)));  // memcpy
          screen->refresh = 1;
          screen->unknown_9716 = 1;
          screen->edit_row = 0;
          screen->unknown_30752 = 5;
          OpenPage(screen, VinylPage::kActions, VinylPage::kEdit, kOpenEdit);
          break;
        case kOrder:
          screen->refresh = 1;
          screen->unknown_9716 = 1;
          screen->order_slot = int32_t(screen->editor_slot);
          OpenPage(screen, VinylPage::kActions, VinylPage::kOrder, kOpenOrder);
          BeginLayerOrder(screen);
          break;
        case kImage:
          picker_ticks = 1;
          screen->image_group = 0;
          screen->picked_image = uint32_t(*Element<i32_be>(AddressOf(screen->saved_vinyl_ids), layer));
          RestoreListTextures(screen);
          break;
        case kRemove:
          screen->refresh = 1;
          screen->unknown_9716 = 1;
          screen->sticker_dialog_row = 0;
          OpenPage(screen, VinylPage::kActions, kRemoveDialog, kOpenDialog);
          break;
        default:
          break;
      }
    } else if (Pressed(g, mapper, kBack)) {
      PlayMenuSound(g, 2);
      screen->refresh = 1;
      screen->history_depth = uint8_t(screen->history_depth - 1);
      screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
      ResetCommandQueue(screen->pages, screen->state);
      QueueCommands(screen->pages, kBackToLayers, -1, screen->state);
    }
    if (picker_ticks == 0) {
      MoveLayerActions(g, screen);
      return;
    }
  }
  // The picker opening.
  picker_ticks = picker_ticks + 1;
  if (operation == kImage) {
    TickPickerOpening(g, screen, picker_ticks, VinylPage::kActions);
  }
  if (picker_ticks == 0) {
    MoveLayerActions(g, screen);
  }
}

namespace {

// The history popped until `page` comes up (as the game does it, without a
// stop at its bottom).
void PopHistoryTo(TuningScreen* screen, int32_t page) {
  do {
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
  } while (screen->state != page);
}

}  // namespace

// TuningScreen::InputLayerEdit (sub_82202F10): the layer's edit list (move,
// rotate, scale, flip, look, then the buttons OK and back): up and down step
// through the list (from its ends to the button last on), left and right
// between the buttons. A opens the row's page, flips the decal, keeps the
// edit (OK: back to the layers) or goes back to the actions; B goes to the
// back button.
void InputLayerEdit(Guest& g, TuningScreen* screen) {
  enum Row : int32_t { kMove, kRotate, kScale, kFlip, kLook, kOk, kReturn };
  // The command queue's steps out of the edit list.
  constexpr int32_t kRowPages[3] = {VinylPage::kPosition, VinylPage::kAngle, VinylPage::kScale};
  constexpr int32_t kOpenRow[3] = {25, 26, 27};  // Move, rotate, scale.
  constexpr int32_t kOpenView = 29;
  constexpr int32_t kOtherItemActions = 36;  // Outside the vinyl item.
  ActionMapperEntry* mapper = PlayerMapper();
  UpdateLayerHold(g, screen, mapper);
  i32_be& row = screen->edit_row;
  // unknown_30752: the button the cursor goes to from the list's ends.
  const auto step_buttons = [&](int32_t step) {
    if (row != kOk && row != kReturn) {
      return;
    }
    PlayMenuSound(g, 4);
    row = row + step;
    screen->refresh = 1;
    if (row > kReturn) {
      row = kOk;
    } else if (row < kOk) {
      row = kReturn;
    }
    screen->unknown_30752 = int32_t(row);
  };
  const auto open_page = [&](int32_t page, int32_t command) {
    OpenPage(screen, VinylPage::kEdit, page, command);
  };
  const auto back_up_decal = [&] {
    screen->unknown_9716 = 1;
    renderer::Memcpy(g, AddressOf(&screen->vinyl_backup), AddressOf(&screen->decal),
           uint32_t(sizeof(TuningDecal)));  // memcpy
  };
  if (Fired(g, mapper, kUp, kUpAlt)) {
    PlayMenuSound(g, 4);
    screen->refresh = 1;
    if (row == kOk || row == kReturn) {
      row = kLook;
    } else {
      row = row - 1;
      if (row < 0) {
        row = int32_t(screen->unknown_30752);
      }
    }
  } else if (Fired(g, mapper, kDown, kDownAlt)) {
    PlayMenuSound(g, 4);
    screen->refresh = 1;
    if (row == kOk || row == kReturn) {
      row = kMove;
    } else {
      row = row + 1;
      if (row > kLook) {
        row = int32_t(screen->unknown_30752);
      }
    }
  } else if (Fired(g, mapper, kLeft, kLeftAlt)) {
    step_buttons(-1);
  } else if (Fired(g, mapper, kRight, kRightAlt)) {
    step_buttons(1);
  } else if (Holding(g, mapper)) {
  } else if (Pressed(g, mapper, kAccept)) {
    PlayMenuSound(g, 0);
    screen->refresh = 1;
    switch (uint32_t(int32_t(row))) {
      case kMove:
      case kRotate:
      case kScale:
        back_up_decal();
        open_page(kRowPages[row], kOpenRow[row]);
        break;
      case kFlip:
        screen->decal.flip = screen->decal.flip == 0 ? 1 : 0;
        break;
      case kLook:
        screen->unknown_9716 = 1;
        open_page(VinylPage::kView, kOpenView);
        break;
      case kOk:
        // The edit kept: back to the layer list.
        PopHistoryTo(screen, VinylPage::kLayers);
        ResetCommandQueue(screen->pages, screen->state);
        QueueCommands(screen->pages, kOpenLayers, -1, screen->state);
        renderer::Memcpy(g, AddressOf(Element<TuningDecal>(AddressOf(screen->saved_vinyls), PageLayer(screen, screen->editor_slot))),
               AddressOf(&screen->decal), uint32_t(sizeof(TuningDecal)));  // memcpy
        break;
      case kReturn:
        // Back to the actions (from the image picker's way in, past it).
        screen->history_depth = uint8_t(screen->history_depth - 1);
        screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
        if (screen->state == VinylPage::kImages) {
          PopHistoryTo(screen, VinylPage::kLayers);
          screen->state = VinylPage::kActions;
          screen->history_depth = uint8_t(screen->history_depth + 1);
        }
        ResetCommandQueue(screen->pages, screen->state);
        QueueCommands(screen->pages,
                      screen->category == 5 && screen->item == 6 ? kOpenActions : kOtherItemActions,
                      -1, screen->state);
        break;
      default:
        break;
    }
  } else if (Pressed(g, mapper, kBack)) {
    PlayMenuSound(g, 2);
    screen->refresh = 1;
    row = kReturn;
  }
  MoveLayerEdit(g, screen);
}

namespace {

// The word at `index` of a word array swaps with the next.
void SwapWithNext(uint32_t array, int32_t index) {
  u32_be& first = *Element<u32_be>(array, uint32_t(index));
  u32_be& second = *Element<u32_be>(array, uint32_t(index + 1));
  const uint32_t value = first;
  first = uint32_t(second);
  second = value;
}

// The order page's A, ten ticks on: the page's three layer rows put back in
// place, the layers' entries (0 to 2, or 21 to 23) take the textures of the
// entries they now are, and the rows' movie slots show them.
void ShowNewLayerOrder(Guest& g, TuningScreen* screen, UiMovie* movie) {
  constexpr int32_t kRowScenes[2] = {28, 27};
  // The rows' y (read from the image): 0, 104, 208 on page 0; 0, 80, 160 on page 1.
  constexpr uint32_t kRowY[2][3] = {{kZero, 0x8200C7B4, 0x8200C7B0},
                                    {kZero, 0x82001E64, 0x82008178}};
  constexpr int32_t kFirstEntry[2] = {0, 21};
  constexpr uint32_t kRowSlots[2][3] = {{181, 183, 184}, {175, 177, 178}};
  game::ShowOptionMarks(g, screen, 0u);  // TuningScreen::ShowOptionMarks
  uint32_t page;
  if (!VinylPageOf(screen, &page)) {
    return;
  }
  for (int32_t k = 0; k < 3; k++) {
    NodeAt(UiMovieFindNode(movie, kRowScenes[page], 2 + k))->y = *At<f32_be>(kRowY[page][k]);
  }
  DecalImages& images = screen->decal_images;
  const uint32_t entries = AddressOf(images.images);
  const int32_t first = kFirstEntry[page];
  KeptTexture moved[3];
  for (int32_t k = 0; k < 3; k++) {
    const DecalImage* from =
        Element<DecalImage>(entries, uint32_t(first + int32_t(screen->layer_order_indices[k])));
    moved[k].header = uint32_t(from->texture_header);
    moved[k].data = uint32_t(from->texture_data);
  }
  for (int32_t k = 0; k < 3; k++) {
    images.images[first + k].texture_header = uint32_t(moved[k].header);
    images.images[first + k].texture_data = uint32_t(moved[k].data);
  }
  for (int32_t k = 0; k < 3; k++) {
    TextureSlot(movie, kRowSlots[page][k]) = uint32_t(images.images[first + k].texture_header);
  }
}

}  // namespace

// TuningScreen::InputLayerOrder (sub_82207FB8): the order page: up and down
// move the layer through the page's three (its records and textures swapped
// as it goes); A plays the order out and, ten ticks on, the page's layers
// show their new order; at thirteen the editor goes back to the layer list. B
// goes back to the actions.
void InputLayerOrder(Guest& g, TuningScreen* screen) {
  // Movie 13's named animations: by page, the buttons' row and the first
  // layer's leave (four apart); the order's end.
  constexpr int32_t kButtonRows[2] = {213, 189};
  constexpr int32_t kFirstLeaves[2] = {202, 176};
  constexpr int32_t kOrderDone = 237;
  // The command queue's steps.
  constexpr int32_t kMoveStep = 20;
  constexpr int32_t kBackToActions = 21;
  // Ticks counted after A (a global, 0 when the page takes input).
  u32_be& ticks = *At<u32_be>(0x826C7F68);
  // The game's frame: SwapLayerRecords copies through a temporary below it.
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  screen->order_move = 0;
  // The layer moved a row up (-1) or down (1): it swaps places with the
  // row's layer in the work list, the index list, the saved records and the
  // textures.
  const auto move_layer = [&](int32_t step) {
    PlayMenuSound(g, 4);
    screen->refresh = 1;
    screen->order_move = step < 0 ? 1 : 2;
    const int32_t upper = step < 0 ? screen->order_slot - 1 : int32_t(screen->order_slot);
    screen->order_slot = screen->order_slot + step;
    SwapWithNext(AddressOf(screen->layer_order), upper);
    SwapWithNext(AddressOf(screen->layer_order_indices), upper);
    // unknown_9644 and unknown_9648: the two records swapped.
    screen->unknown_9644 =
        uint32_t(*Element<u32_be>(AddressOf(screen->layer_order_indices), uint32_t(upper + 1)));
    screen->unknown_9648 =
        uint32_t(*Element<u32_be>(AddressOf(screen->layer_order_indices), uint32_t(upper)));
    SwapLayerRecords(g, screen, upper + 1, upper);
    SwapOrderTextures(screen);
    QueueCommands(screen->pages, kMoveStep, -1, VinylPage::kOrder);
  };
  if (ticks == 0) {
    if (Fired(g, mapper, kUp, kUpAlt)) {
      if (screen->order_slot > 0) {
        move_layer(-1);
      }
    } else if (Fired(g, mapper, kDown, kDownAlt)) {
      if (screen->order_slot < int32_t(screen->unknown_30792)) {
        move_layer(1);
      }
    } else if (Holding(g, mapper)) {
    } else if (Pressed(g, mapper, kAccept)) {
      PlayMenuSound(g, 0);
      ticks = 1;
      screen->refresh = 1;
      uint32_t page;
      if (VinylPageOf(screen, &page)) {
        UiMoviePlayNamed(g, movie, kButtonRows[page], 1, 0, 0, 0);
        const int32_t leave = kFirstLeaves[page] + screen->editor_slot * 4;
        UiMovieFinishNamed(g, movie, leave);
        UiMoviePlayNamed(g, movie, kFirstLeaves[page] + screen->editor_slot * 4, 0, 0, 0, 0);
      }
    } else if (Pressed(g, mapper, kBack)) {
      PlayMenuSound(g, 2);
      BackToPageBefore(screen);
      QueueCommands(screen->pages, kBackToActions, kOpenActions, screen->state);
    }
  }
  if (ticks != 0) {
    ticks = ticks + 1;
    if (ticks == 10) {
      ShowNewLayerOrder(g, screen, movie);
    } else if (ticks == 13) {
      ticks = 0;
      FinishAndPlay(g, movie, kOrderDone);
      screen->refresh = 1;
      PopHistoryTo(screen, VinylPage::kLayers);
      ResetCommandQueue(screen->pages, screen->state);
      QueueCommands(screen->pages, kOpenLayers, -1, screen->state);
      screen->editor_slot = int32_t(screen->order_slot);
      EndLayerOrder(screen);
      screen->editor_slot = int32_t(screen->order_slot);
    }
  }
  ShowOrderNodes(g, screen);
  if (ticks == 0) {
    MoveLayerOrder(g, screen);
  }
}

namespace {

// The image picker's waits (globals, 0 when none): after A until the picked
// image has loaded, after a left or right step until the image coming into the
// list has loaded, and the ticks after a group step (the shoulders).
constexpr uint32_t kPickWait = 0x826C7F5C;
constexpr uint32_t kStepWait = 0x826C7F58;
// The last step: 1 left, 2 right (kept in unknown_9640 once its image loads).
constexpr uint32_t kStepDirection = 0x826C7F54;
constexpr uint32_t kGroupTicks = 0x826C7F50;
// Nonzero: the edited layer's node shows while the picker is open (a global the
// picker only reads).
constexpr uint32_t kShowEditedLayer = 0x826262B8;

// The shoulders step through the image groups (page 1's twelve).
constexpr uint32_t kPreviousGroup = 161;
constexpr uint32_t kNextGroup = 162;
constexpr int32_t kLastGroup = 11;

// A reset decal's scale (1, read from the image).
constexpr uint32_t kUnitScale = 0x82000A20;

// The command queue's step that plays the list's scroll (Command23, by
// unknown_9640).
constexpr int32_t kOpenListStep = 23;

// The list's window: nine entries (12 to 20 on page 0, 33 to 41 on page 1)
// with the picked image in the middle (16 or 37). Page 0 has five images (162
// on), page 1 194 (188 on); page 1's next group loads into entries 42 to 50.
constexpr int32_t kListLength = 9;
constexpr int32_t kPage0List = 12;
constexpr int32_t kPage1List = 33;
constexpr int32_t kPage1NextList = 42;
constexpr int32_t kPage0Picked = 16;
constexpr int32_t kPage1Picked = 37;
constexpr int32_t kPage0ImageCount = 5;
constexpr int32_t kPage1ImageCount = 194;
constexpr int32_t kPage0FirstImage = 162;
constexpr int32_t kPage1FirstImage = 188;
// Page 0's list textures are kept from kept 6 on.
constexpr int32_t kPage0ListKept = 6;

// The image `index` places from the picked one (wrapped within the page's
// images).
uint32_t Page0Image(int32_t index) {
  return uint32_t(WrapOnce(WrapOnce(index, kPage0ImageCount), kPage0ImageCount) +
                  kPage0FirstImage);
}
uint32_t Page1Image(int32_t index) {
  return uint32_t(WrapOnce(index, kPage1ImageCount) + kPage1FirstImage);
}

DecalImage* ImageEntry(DecalImages* images, int32_t index) {
  return Element<DecalImage>(AddressOf(images->images), uint32_t(index));
}

// The edited layer's row shows the picked image (movie 13 slot 191 + layer on
// page 0, 194 + layer on page 1).
void ShowPickedOnLayer(UiMovie* movie, TuningScreen* screen, uint32_t page) {
  const DecalImages& images = screen->decal_images;
  if (page == 0) {
    TextureSlot(movie, uint32_t(screen->editor_slot + 191)) =
        uint32_t(images.images[kPage0Picked].texture_header);
  } else {
    TextureSlot(movie, uint32_t(screen->editor_slot + 194)) =
        uint32_t(images.images[kPage1Picked].texture_header);
  }
}

void SwapWithKept(DecalImage* image, KeptTexture* kept) {
  const uint32_t header = image->texture_header;
  const uint32_t data = image->texture_data;
  image->texture_header = uint32_t(kept->header);
  image->texture_data = uint32_t(kept->data);
  kept->header = header;
  kept->data = data;
}

void CopyTexture(DecalImage* to, const DecalImage* from) {
  to->texture_header = uint32_t(from->texture_header);
  to->texture_data = uint32_t(from->texture_data);
}

// Two entries swapped whole through the spare entry.
void SwapThroughSpare(Guest& g, DecalImages* images, int32_t a, int32_t b) {
  constexpr uint32_t kSize = sizeof(DecalImage);
  renderer::Memcpy(g, AddressOf(&images->spare), AddressOf(ImageEntry(images, a)), kSize);  // memcpy
  renderer::Memcpy(g, AddressOf(ImageEntry(images, a)), AddressOf(ImageEntry(images, b)), kSize);
  renderer::Memcpy(g, AddressOf(ImageEntry(images, b)), AddressOf(&images->spare), kSize);
}

// Left or right: the picked image steps (wrapping over the list), the list
// scrolls one along and loads the image coming in at its end; the page waits
// for it. The direction is kept for the list's step.
void StepPickedImage(Guest& g, TuningScreen* screen, UiMovie* movie, bool right) {
  PlayMenuSound(g, 4);
  *At<u32_be>(kStepWait) = 1;
  screen->refresh = 1;
  int32_t picked = int32_t(screen->picked_image);
  if (right) {
    picked = picked + 1;
    if (picked > int32_t(screen->last_image)) {
      picked = 0;
    }
  } else {
    picked = picked - 1;
    if (picked < 0) {
      picked = int32_t(screen->last_image);
    }
  }
  screen->picked_image = uint32_t(picked);
  DecalImages* images = &screen->decal_images;
  const int32_t direction = right ? 1 : 0;
  const int32_t incoming = right ? picked + 4 : picked - 4;
  uint32_t page;
  if (VinylPageOf(screen, &page)) {
    if (page == 0) {
      DecalImagesScroll(g, images, direction, kPage0List, kListLength, Page0Image(incoming));
    } else {
      SetImageGroup(screen, int32_t(screen->picked_image));
      DecalImagesScroll(g, images, direction, kPage1List, kListLength, Page1Image(incoming));
    }
    ShowPickedOnLayer(movie, screen, page);
  }
  *At<u32_be>(kStepDirection) = right ? 2 : 1;
}

// The shoulders. Page 0: the list's textures swap with the kept ones and the
// first image is picked. Page 1: the next or previous group (wrapping), its
// first image picked and its window loading into the second list.
void StepImageGroup(Guest& g, TuningScreen* screen, UiMovie* movie, ActionMapperEntry* mapper) {
  PlayMenuSound(g, 4);
  *At<u32_be>(kGroupTicks) = 1;
  screen->refresh = 1;
  DecalImages* images = &screen->decal_images;
  if (screen->editor_page == 0) {
    screen->picked_image = 0;
    for (int32_t k = 0; k < kListLength; k++) {
      SwapWithKept(&images->images[kPage0List + k], &images->kept[kPage0ListKept + k]);
      BindVinylTexture(images, kPage0List + k, 0);
    }
    ShowPickedOnLayer(movie, screen, 0);
  } else if (screen->editor_page == 1) {
    if (MapperReads(g, mapper, ActionMapperSlots::kFired, kNextGroup)) {
      int32_t group = int32_t(screen->image_group) + 1;
      if (group > kLastGroup) {
        group = 0;
      }
      screen->image_group = uint32_t(group);
    } else if (MapperReads(g, mapper, ActionMapperSlots::kFired, kPreviousGroup)) {
      int32_t group = int32_t(screen->image_group) - 1;
      if (group < 0) {
        group = kLastGroup;
      }
      screen->image_group = uint32_t(group);
    }
    SetGroupImage(screen, screen->image_group);
    for (int32_t k = 0; k < kListLength; k++) {
      DecalImagesFreeTexture(g, images, kPage1NextList + k);
    }
    DecalImagesLoadWindow(g, images, int32_t(Page1Image(int32_t(screen->picked_image) - 4)),
                          kPage1NextList, kListLength, 1);
  }
}

// A: the layer takes the picked image, back on the edit page. With the preview
// button fired too the layer's saved decal comes back, else the decal resets.
// The layer's entries (and their list rows') reload with the image; the page
// waits for them.
void PickImage(Guest& g, TuningScreen* screen, ActionMapperEntry* mapper) {
  PlayMenuSound(g, 0);
  *At<u32_be>(kPickWait) = 1;
  if (Pressed(g, mapper, kAccept) &&
      MapperReads(g, mapper, ActionMapperSlots::kFired, kPreviewHold)) {
    screen->state = VinylPage::kEdit;
    TuningDecal* saved = Element<TuningDecal>(AddressOf(screen->saved_vinyls),
                                              PageLayer(screen, screen->editor_slot));
    renderer::Memcpy(g, AddressOf(&screen->decal), AddressOf(saved), uint32_t(sizeof(TuningDecal)));  // memcpy
  } else if (Pressed(g, mapper, kAccept)) {
    screen->state = VinylPage::kEdit;
    const float angle = ImageFloat(kZero);
    const float scale = ImageFloat(kUnitScale);
    TuningDecal* saved = Element<TuningDecal>(AddressOf(screen->saved_vinyls),
                                              PageLayer(screen, screen->editor_slot));
    for (TuningDecal* decal : {&screen->decal, saved}) {
      decal->x = 0;
      decal->y = 0;
      decal->angle = angle;
      decal->scale = scale;
      decal->flip = 0;
      decal->unknown_20 = 0;
    }
  }
  DecalImages* images = &screen->decal_images;
  int32_t entry;
  int32_t row_entry;
  int32_t first_image;
  if (screen->editor_page == 0) {
    entry = 3;
    row_entry = 9;
    first_image = kPage0FirstImage;
  } else if (screen->editor_page == 1) {
    entry = 24;
    row_entry = 30;
    first_image = kPage1FirstImage;
  } else {
    return;
  }
  DecalImagesFreeTexture(g, images, screen->editor_slot + entry);
  DecalImagesFreeTexture(g, images, screen->editor_slot + row_entry);
  DecalImagesReload(g, images, screen->picked_image + uint32_t(first_image),
                    uint32_t(screen->editor_slot + entry));
  DecalImagesReload(g, images, screen->picked_image + uint32_t(first_image),
                    uint32_t(screen->editor_slot + row_entry));
}

// B: back to the page before; the layer's row gets its own texture back and
// the layers (empty layer) or the layer's actions open.
void LeavePicker(Guest& g, TuningScreen* screen) {
  PlayMenuSound(g, 2);
  BackToPageBefore(screen);
  DecalImages* images = &screen->decal_images;
  if (screen->editor_page == 0) {
    BindVinylTexture(images, screen->editor_slot + 6, 0);
  } else if (screen->editor_page == 1) {
    BindVinylTexture(images, screen->editor_slot + 27, 1);
  }
  const int32_t id = *Element<i32_be>(AddressOf(screen->saved_vinyl_ids),
                                      PageLayer(screen, screen->editor_slot));
  QueueCommands(screen->pages, id == -1 ? kOpenLayers : kOpenActions, -1, screen->state);
}

// The picked image loaded: the page the pick came from goes on (the edit
// page, with the picker in its history; the actions; the layers), the layer
// takes the image's id, and its layer and order entries swap with the loaded
// ones (3 to 5 with 0 to 2, 9 to 11 with 6 to 8 on page 0; 24 to 26 with 21 to
// 23, 30 to 32 with 27 to 29 on page 1).
void FinishPick(Guest& g, TuningScreen* screen, UiMovie* movie) {
  if (!DecalImagesAllLoaded(&screen->decal_images)) {
    return;
  }
  *At<u32_be>(kPickWait) = 0;
  screen->refresh = 1;
  const int32_t state = screen->state;
  i32_be& id = *Element<i32_be>(AddressOf(screen->saved_vinyl_ids),
                                PageLayer(screen, screen->editor_slot));
  if (state == VinylPage::kEdit) {
    screen->unknown_9716 = 1;
    *Element<i32_be>(AddressOf(screen->history), screen->history_depth) = VinylPage::kImages;
    screen->history_depth = uint8_t(screen->history_depth + 1);
    screen->edit_row = 0;
    screen->unknown_30752 = 5;
    ResetCommandQueue(screen->pages, screen->state);
    QueueCommands(screen->pages, kOpenPageBefore, -1, screen->state);
  } else if (state == VinylPage::kActions) {
    FinishAndPlay(g, movie, kLayerFilled);
    ResetCommandQueue(screen->pages, screen->state);
    QueueCommands(screen->pages, kOpenActions, -1, screen->state);
  } else if (state == VinylPage::kLayers) {
    if (id == -1) {
      FinishAndPlay(g, movie, kLayerEmpty);
    }
    ResetCommandQueue(screen->pages, screen->state);
    QueueCommands(screen->pages, kOpenLayers, -1, screen->state);
  }
  id = int32_t(screen->picked_image);
  DecalImages* images = &screen->decal_images;
  const int32_t slot = screen->editor_slot;
  if (screen->editor_page == 0) {
    SwapThroughSpare(g, images, slot + 3, slot);
    SwapThroughSpare(g, images, slot + 9, slot + 6);
    BindVinylTexture(images, screen->editor_slot, 0);
    BindVinylTexture(images, screen->editor_slot + 6, 0);
  } else if (screen->editor_page == 1) {
    SwapThroughSpare(g, images, slot + 24, slot + 21);
    SwapThroughSpare(g, images, slot + 30, slot + 27);
    BindVinylTexture(images, screen->editor_slot + 21, 1);
    BindVinylTexture(images, screen->editor_slot + 27, 1);
  }
}

// The stepped-in image loaded: the list plays its step (unknown_9640 the
// direction) on the picker page.
void FinishStep(TuningScreen* screen) {
  u32_be& direction = *At<u32_be>(kStepDirection);
  if (!DecalImagesAllLoaded(&screen->decal_images) || direction == 0) {
    return;
  }
  *At<u32_be>(kStepWait) = 0;
  screen->unknown_9640 = int32_t(uint32_t(direction));
  QueueCommands(screen->pages, kOpenListStep, -1, VinylPage::kImages);
  direction = 0;
}

// The ticks after a group step. Page 0: at three, the list's textures are kept
// (kept 6 to 14 freed first). Page 1, counted only while every image has
// loaded: on the first the new group's window (42 to 50) swaps into the list
// and the movie's six list slots (160 to 165) and the layer's row show it; at
// three the old textures are freed and the list's copied into 42 to 50.
void TickGroupStep(Guest& g, TuningScreen* screen, UiMovie* movie) {
  u32_be& ticks = *At<u32_be>(kGroupTicks);
  DecalImages* images = &screen->decal_images;
  if (screen->editor_page == 0) {
    ticks = ticks + 1;
    if (ticks != 3) {
      return;
    }
    ticks = 0;
    for (int32_t k = 0; k < kListLength; k++) {
      DecalImagesFreeKept(g, images, kPage0ListKept + k);
      KeptTexture& kept = images->kept[kPage0ListKept + k];
      kept.header = uint32_t(images->images[kPage0List + k].texture_header);
      kept.data = uint32_t(images->images[kPage0List + k].texture_data);
    }
  } else if (screen->editor_page == 1) {
    if (!DecalImagesAllLoaded(images)) {
      return;
    }
    if (ticks == 1) {
      for (int32_t k = 0; k < kListLength; k++) {
        SwapTextures(&images->images[kPage1NextList + k], &images->images[kPage1List + k]);
      }
      for (uint32_t k = 0; k < 6; k++) {
        TextureSlot(movie, 160 + k) = uint32_t(images->images[35 + k].texture_header);
      }
      ShowPickedOnLayer(movie, screen, 1);
    }
    ticks = ticks + 1;
    if (ticks != 3) {
      return;
    }
    ticks = 0;
    for (int32_t k = 0; k < kListLength; k++) {
      DecalImagesFreeTexture(g, images, kPage1NextList + k);
      CopyTexture(&images->images[kPage1NextList + k], &images->images[kPage1List + k]);
    }
  }
}

}  // namespace

// TuningScreen::InputVinylImages (sub_822036F8): the image picker. Left and
// right step the picked image through the list, the shoulders through the
// groups (page 1) or the kept list (page 0); A gives the edited layer the
// picked image and goes on to the edit page, B goes back. While a step's or the
// pick's images load the page takes no input and counts on; the list's move
// plays once nothing waits.
void InputVinylImages(Guest& g, TuningScreen* screen) {
  // The original's frame: the image loads' callees keep their records below it.
  guest::StackFrame frame(g.ctx, 240);
  UiMovie* movie = VinylMovie();
  ActionMapperEntry* mapper = PlayerMapper();
  const u32_be& pick_wait = *At<u32_be>(kPickWait);
  const u32_be& step_wait = *At<u32_be>(kStepWait);
  const u32_be& group_ticks = *At<u32_be>(kGroupTicks);
  if (pick_wait == 0 && step_wait == 0 && group_ticks == 0) {
    if (Fired(g, mapper, kLeft, kLeftAlt)) {
      StepPickedImage(g, screen, movie, false);
    } else if (Fired(g, mapper, kRight, kRightAlt)) {
      StepPickedImage(g, screen, movie, true);
    } else if (Holding(g, mapper)) {
      // The hold button: nothing else.
    } else if (Fired(g, mapper, kPreviousGroup, kNextGroup)) {
      StepImageGroup(g, screen, movie, mapper);
    } else if (Pressed(g, mapper, kAccept) ||
               // The game asks again, with the preview button.
               (Pressed(g, mapper, kAccept) &&
                MapperReads(g, mapper, ActionMapperSlots::kFired, kPreviewHold))) {
      PickImage(g, screen, mapper);
    } else if (Pressed(g, mapper, kBack)) {
      LeavePicker(g, screen);
    }
  }
  if (pick_wait != 0) {
    FinishPick(g, screen, movie);
  }
  if (step_wait != 0) {
    FinishStep(screen);
  }
  if (group_ticks != 0) {
    TickGroupStep(g, screen, movie);
  }
  // The edited layer's node (19 + layer on page 0, 22 + layer on page 1).
  uint32_t page;
  if (VinylPageOf(screen, &page)) {
    const int32_t node = screen->editor_slot + (page == 0 ? 19 : 22);
    if (*At<u32_be>(kShowEditedLayer) != 0) {
      Show(g, movie, -1, node);
    } else {
      Hide(g, movie, -1, node);
    }
  }
  if (pick_wait == 0 && step_wait == 0 && group_ticks == 0) {
    MoveVinylImages(g, screen);
  }
}

// TuningScreen::LoadDecalImages (sub_821FCF50): on the vinyl item, each page's
// entries load: its three layers' images (four times over, for the layer
// list, the order page and the rows), the image list's nine around the first
// image, and page 1's second list. On the sticker item every sticker image
// loads, then the sticker sheet.
void LoadDecalImages(Guest& g, TuningScreen* screen) {
  // The image ids' first by kind (vinyl page 0, vinyl page 1, stickers) and the
  // sheet's asset.
  constexpr int32_t kPage0Images = 162;
  constexpr int32_t kPage1Images = 188;
  constexpr int32_t kPage1ImageCount = 194;
  constexpr uint32_t kStickerAssets = 382;
  constexpr int32_t kStickerImages = 199;
  constexpr uint32_t kStickerSheet = 22603;
  DecalImages* images = &screen->decal_images;
  if (screen->category != 5 || screen->item != 6) {
    for (int32_t k = 0; k < kStickerImages; k++) {
      DecalImagesLoad(g, images, kStickerAssets + uint32_t(k), k);
    }
    DecalImagesLoad(g, images, kStickerSheet, kStickerImages);
    return;
  }
  const auto request = [&](int32_t id, int32_t entry) {
    DecalImagesRequest(g, images, uint32_t(id), uint32_t(entry));
  };
  for (int32_t entry = 0; entry < 12; entry++) {
    request(screen->vinyl_ids[entry % 3] + kPage0Images, entry);
  }
  for (int32_t k = -4; k <= 4; k++) {
    request(WrapOnce(WrapOnce(k, 5), 5) + kPage0Images, k + 16);
  }
  for (int32_t entry = 21; entry < 33; entry++) {
    request(screen->vinyl_ids[3 + (entry - 21) % 3] + kPage1Images, entry);
  }
  for (int32_t k = -4; k <= 4; k++) {
    request(WrapOnce(k, kPage1ImageCount) + kPage1Images, k + 37);
    request(WrapOnce(k + 43, kPage1ImageCount) + kPage1Images, k + 46);
  }
}

}  // namespace game

using game::TuningScreen;
using guest::At;

#define SBX_VINYL_EDITOR(address, body)                                    \
  extern "C" GUEST_FUNC(sub_##address) {                                   \
    GUEST_FUNC_PROLOGUE();                                                 \
    guest::Guest g(ctx, base);                                             \
    [[maybe_unused]] TuningScreen* screen = At<TuningScreen>(ctx.r3.u32);  \
    body;                                                                  \
  }

// r3 the screen throughout.
SBX_VINYL_EDITOR(822026E0, game::LoadPageLayouts(screen))  // LoadPageLayouts
SBX_VINYL_EDITOR(821FB658, game::SwapLayerRecords(g, screen, ctx.r4.s32, ctx.r5.s32))  // SwapLayerRecords: r4, r5 the layers
SBX_VINYL_EDITOR(82201B18, game::ShowOrderNodes(g, screen))  // ShowOrderNodes
SBX_VINYL_EDITOR(821FFF50, game::LeaveVinylView(g, screen))  // LeaveVinylView
SBX_VINYL_EDITOR(82201E28, game::BindVinylTextures(screen))  // BindVinylTextures
SBX_VINYL_EDITOR(82205D38, game::SwapOrderTextures(screen))  // SwapOrderTextures
SBX_VINYL_EDITOR(82202008, game::StoreVinyls(screen))  // StoreVinyls
SBX_VINYL_EDITOR(82202190, game::LoadVinyls(g, screen))  // LoadVinyls
SBX_VINYL_EDITOR(822001C8, game::MoveLayerOrder(g, screen))  // MoveLayerOrder
SBX_VINYL_EDITOR(82200940, game::MoveVinylImages(g, screen))  // MoveVinylImages
SBX_VINYL_EDITOR(82200D38, game::InputVinylView(g, screen))  // InputVinylView
SBX_VINYL_EDITOR(821FF608, game::MoveDecalAngle(g, screen))  // MoveDecalAngle
SBX_VINYL_EDITOR(821FFA30, game::MoveDecalScale(g, screen))  // MoveDecalScale
SBX_VINYL_EDITOR(821FEFF0, game::MoveDecalPosition(g, screen))  // MoveDecalPosition
SBX_VINYL_EDITOR(821FD4E0, game::MoveVinylMenu(g, screen))  // MoveVinylMenu
SBX_VINYL_EDITOR(821FE370, game::MoveLayerActions(g, screen))  // MoveLayerActions
SBX_VINYL_EDITOR(82204850, game::InputDecalPosition(g, screen))  // InputDecalPosition
SBX_VINYL_EDITOR(82204D48, game::InputDecalAngle(g, screen))  // InputDecalAngle
SBX_VINYL_EDITOR(82205120, game::InputDecalScale(g, screen))  // InputDecalScale
SBX_VINYL_EDITOR(82202970, game::InputVinylPages(g, screen))  // InputVinylPages
SBX_VINYL_EDITOR(821FDC60, game::MoveVinylLayers(g, screen))  // MoveVinylLayers
SBX_VINYL_EDITOR(821FE8A0, game::MoveLayerEdit(g, screen))  // MoveLayerEdit
SBX_VINYL_EDITOR(82206AE0, game::InputVinylLayers(g, screen))  // InputVinylLayers
SBX_VINYL_EDITOR(82207538, game::InputLayerActions(g, screen))  // InputLayerActions
SBX_VINYL_EDITOR(82202F10, game::InputLayerEdit(g, screen))  // InputLayerEdit
SBX_VINYL_EDITOR(82207FB8, game::InputLayerOrder(g, screen))  // InputLayerOrder
SBX_VINYL_EDITOR(821FCF50, game::LoadDecalImages(g, screen))  // LoadDecalImages
SBX_VINYL_EDITOR(822036F8, game::InputVinylImages(g, screen))  // InputVinylImages
