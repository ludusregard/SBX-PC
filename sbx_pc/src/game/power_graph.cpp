// The power graph: the torque and power curves' lines, the screens that draw
// them, and the type 6 and 7 modes' power graph screen.
// PowerGraph::Draw (sub_8217A620) is called through Guest::Call: subtick wraps it.

#include "base/float_convert.h"
#include "game/power_graph.h"
#include "game/car_registry.h"
#include "base/settings.h"
#include "game/car_makers.h"
#include "game/career.h"
#include "game/command_list.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/math.h"
#include "game/memory.h"
#include "game/menu.h"
#include "game/menu_sounds.h"
#include "game/minimap.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_overlays.h"
#include "game/race_screens.h"
#include "game/spec_sheet.h"
#include "game/render_services.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "subtick/per_frame_logic.h"
#include "game/units.h"

#include <bit>
#include <climits>
#include <cmath>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::u16_be;


// ---- The lines

// What PowerGraph::Draw records one segment of a curve from: a sprite (its
// world matrix, two ends and their colors as red, green, blue, alpha words).
struct GraphLine {
  struct End {
    f32_be x, y, z;
    uint8_t unknown_12[4];
  };
  struct Color {
    u32_be red, green, blue, alpha;
  };

  Matrix world;
  uint8_t unknown_64[16];
  End ends[2];
  Color colors[2];
};
GUEST_OFFSET(GraphLine, ends, 80);
GUEST_OFFSET(GraphLine, colors, 112);
GUEST_SIZE(GraphLine, 144);

// The render queue and command list the lines go to (written every line).
constexpr uint32_t kLineQueue = 0x826C7E80;
constexpr uint32_t kLineCommandList = 0x826C7E84;

// A primitive's slot: a two-vertex line list.
struct LineCommand {
  u32_be command;    // 13.
  u32_be primitive;  // 2.
  u32_be unknown_8;  // 1.
  u32_be unknown_12;
};
GUEST_SIZE(LineCommand, 16);

constexpr uint32_t kDrawPrimitive = 13;
constexpr uint32_t kLineList = 2;
constexpr uint32_t kEndChunk = 15;

uint32_t RenderScene(Guest& g) {
  return g.CallVirtual(At<u32_be>(*At<u32_be>(kRenderManager)), RenderManagerSlots::kScene);
}

uint32_t ArgbOf(const GraphLine::Color& color) {
  return (uint32_t(color.alpha) << 24) | ((uint32_t(color.red) & 0xFF) << 16) |
         ((uint32_t(color.green) & 0xFF) << 8) | (uint32_t(color.blue) & 0xFF);
}

// Line::RecordFlat (sub_82179558): one segment on the command list, queued
// with its sort key.
void RecordLine(Guest& g, GraphLine* line, uint32_t pass, uint32_t sort_key) {
  const uint32_t list = g.CallVirtual(At<u32_be>(RenderScene(g)), RenderSceneSlots::kCommandList);
  const uint32_t queue = g.CallVirtual(At<u32_be>(RenderScene(g)), RenderSceneSlots::kRenderQueue);
  *At<u32_be>(kLineQueue) = queue;
  *At<u32_be>(kLineCommandList) = list;
  auto command_list = [] { return uint32_t(*At<u32_be>(kLineCommandList)); };

  game::CommandListOpenChunk(g, At<game::CommandList>(list));  // CommandList::OpenChunk
  CommandChunkHeader* header =
      At<CommandChunkHeader>(game::CommandListTake(g, At<game::CommandList>(command_list()), 1u));  // CommandList::AllocateSlots
  game::PrimitiveRecordTransform(g, At<game::CameraPass>(pass), &line->world);  // Primitive::RecordTransform
  LineCommand* command =
      At<LineCommand>(game::CommandListTake(g, At<game::CommandList>(command_list()), 1u));  // CommandList::AllocateSlots
  command->command = kDrawPrimitive;
  command->primitive = kLineList;
  command->unknown_8 = 1;
  command->unknown_12 = 0;
  PrimitiveVertex* vertices =
      At<PrimitiveVertex>(game::CommandListTakeVertices(g, At<game::CommandList>(command_list()), 2u, 1u));  // CommandList::AllocateVertices
  for (int i = 0; i < 2; i++) {
    vertices[i].x = line->ends[i].x;
    vertices[i].y = line->ends[i].y;
    vertices[i].z = line->ends[i].z;
    vertices[i].color = ArgbOf(line->colors[i]);
  }
  u32_be* end = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(command_list()), 1u));  // CommandList::AllocateSlots
  *end = kEndChunk;
  game::CommandListCloseChunk(At<game::CommandList>(command_list()));  // CommandList::CloseChunk
  const uint32_t slots = game::CommandListChunkSlots(At<game::CommandList>(command_list()));  // CommandList::ChunkSlots
  header->unknown_0 = 0;
  header->kind = 0;
  header->link = 0;
  header->unknown_12 = 0;
  header->count = slots - 1;
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(At<u32_be>(*At<u32_be>(kLineQueue)), RenderQueueSlots::kSubmit, header, sort_key);
}

// ---- The graph

// The original's 9,648-byte frame: the power line's 32 segments at +368,
// the torque line's at +4976, the scaled torque at +112 and the power at
// +240 (32 floats each).
struct PowerGraphFrame {
  uint8_t linkage[112];
  f32_be torque[32];
  f32_be power[32];
  GraphLine power_line[32];
  GraphLine torque_line[32];
};
static_assert(offsetof(PowerGraphFrame, power_line) == 368);
static_assert(offsetof(PowerGraphFrame, torque_line) == 4976);
constexpr uint32_t kPowerGraphFrame = 9648;
static_assert(offsetof(CarData, rev_limit) == 1280);

// PowerGraph::Draw (sub_8217A620): two lines of segments from the graph's
// left `x` and base `y`, 6.4 pixels a point, from the car data's torque
// curve (32 points 400 rpm apart): the torque (orange; the points x the
// torque x 0.10197 x 3.2 pixels) and the power (cyan; the torque x
// rpm x 0.0013963 x 0.32, at least 0). Segments are drawn up to the rev
// limit's point (rev limit / 400 + 1), from the second; the first 26 points are
// placed, the rest stay on the base. The segments' empty destructors are
// left out. x and y are the callers' doubles (f1, f2): each sum with them is
// rounded once to float, as the generated code's single adds do.
void DrawPowerGraph(Guest& g, double x, double y, const CarData* car) {
  constexpr float kPointSpacing = 6.4f;        // 0x82009E0C
  constexpr float kTorqueUnits = 0.101971619f;  // 0x82009E00
  constexpr float kRpmStep = 400.0f;            // 0x82009E04
  constexpr float kPowerUnits = 0.00139626348f;  // 0x82009E08
  constexpr float kTorqueHeight = 3.2f;         // 0x820081CC
  constexpr float kPowerHeight = 0.32f;         // 0x82009DFC
  constexpr float kPointsPerRpm = 0.0025f;      // 0x82002CC8
  constexpr float kZero = 0.0f;                 // 0x82000A24
  constexpr float kOne = 1.0f;                  // 0x82000A20
  constexpr int kSegments = 31;
  constexpr int kPlaced = 26;
  constexpr uint32_t kSortKey = 681;
  const GraphLine::Color kTorqueColor{198, 66, 14, 255};
  const GraphLine::Color kPowerColor{44, 242, 242, 255};

  guest::StackFrame frame(g.ctx, kPowerGraphFrame);
  PowerGraphFrame* locals = At<PowerGraphFrame>(frame.Local(0));
  for (int i = 0; i < 32; i++) {
    game::SingleSpriteResetStyle2(At<game::SingleSprite>(AddressOf(&locals->torque_line[i])));  // Sprite::ResetStyle2
  }
  for (int i = 0; i < 32; i++) {
    game::SingleSpriteResetStyle2(At<game::SingleSprite>(AddressOf(&locals->power_line[i])));
  }
  for (int i = 0; i < kSegments; i++) {
    const float start = float(i) * kPointSpacing;
    const float end = float(i + 1) * kPointSpacing;
    for (GraphLine* line : {&locals->torque_line[i], &locals->power_line[i]}) {
      line->ends[0].x = float(double(start) + x);
      line->ends[1].x = float(double(end) + x);
      for (GraphLine::End& point : line->ends) {
        point.y = float(y);
        point.z = kZero;
      }
    }
  }
  const float scale = car->torque;
  for (int i = 0; i < 32; i++) {
    const float torque = float(car->torque_curve[i]) * scale * kTorqueUnits;
    locals->torque[i] = torque;
    const float rpm = float(base::TruncateToInt32(double(float(i + 1) * kRpmStep)));
    const float power = rpm * torque * kPowerUnits;
    locals->power[i] = power >= kZero ? power : kZero;
  }
  for (int i = 0; i < kPlaced; i++) {
    const float torque_y = float(y - double(float(locals->torque[i]) * kTorqueHeight));
    const float power_y = float(y - double(float(locals->power[i]) * kPowerHeight));
    locals->torque_line[i].ends[1].y = torque_y;
    locals->torque_line[i + 1].ends[0].y = torque_y;
    locals->power_line[i].ends[1].y = power_y;
    locals->power_line[i + 1].ends[0].y = power_y;
    for (int end = 0; end < 2; end++) {
      locals->power_line[i].colors[end] = kPowerColor;
      locals->torque_line[i].colors[end] = kTorqueColor;
    }
  }
  const int32_t points = base::TruncateToInt32(
      double(float(std::fma(double(float(car->rev_limit)), double(kPointsPerRpm), double(kOne)))));
  // Segments 1 on are drawn; 0 is placed but never drawn.
  for (int32_t i = 1; i < points; i++) {
    RecordLine(g, Element<GraphLine>(AddressOf(locals->torque_line), uint32_t(i)), kCameraPasses,
               kSortKey);
    RecordLine(g, Element<GraphLine>(AddressOf(locals->power_line), uint32_t(i)), kCameraPasses,
               kSortKey);
  }
}

// ---- The screens that draw the graph

// The stage's holder: PowerGraph::Draw passes the stage on unread.
constexpr uint32_t kStageHolder = 0x826C7E88;

uint32_t Stage() { return At<GarageStageHolder>(*At<u32_be>(kStageHolder))->stage.address; }

// Set while the power graph screen is fully open.
constexpr uint32_t kGraphShown = 0x8280EEC8;

// PowerGraph::Draw (wrapped by subtick): x the graph's left, y its baseline.
void DrawGraph(Guest& g, float x, float y, uint32_t car_data) {
  subtick::PerFrameLogic_DrawPowerGraph(g, Stage(), x, y, car_data);
}

constexpr int32_t kTuningMovie = 2;

// TuningScreen::DrawPowerGraph (sub_821DD790): in state 5 once the open
// animation (5) is past 22 or isn't playing; in state 6 for item 2.
void DrawTuningGraph(Guest& g, TuningScreen* screen) {
  const uint32_t movie = AddressOf(FindMovie(kTuningMovie));
  auto animation_time = [&] {
    g.ctx.f1.f64 = UiMovieAnimationTime(At<UiMovie>(movie), -1, 5);  // UiMovie::AnimationTime
    return g.ctx.f1.f64;
  };
  bool show = false;
  if (screen->state == 5) {
    show = (animation_time() > 22.0 || animation_time() == -1.0) && screen->category == 0 &&
           screen->item <= 2;
  } else if (screen->state == 6) {
    show = screen->category == 0 && screen->item == 2;
  }
  if (show) {
    DrawGraph(g, 1042.0f, 520.0f, AddressOf(&screen->car_data));
  }
}

// CarList::DrawEntryPowerGraph (sub_8224E050): a car made from the entry's
// model, its car data built on the frame, then the graph.
struct EntryGraphFrame {
  uint8_t linkage[80];
  uint8_t car_data[1856];
  uint8_t car[1968];
};
GUEST_OFFSET(EntryGraphFrame, car, 1936);

void DrawEntryGraph(Guest& g, CarDealerEntry* entry) {
  if (*At<u32_be>(kGraphShown) == 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 3920);
  EntryGraphFrame* locals = At<EntryGraphFrame>(frame.Local(0));
  const uint32_t model = entry->car_id;
  GarageCarReset(g, At<GarageCar>(AddressOf(locals->car)));         // GarageCar::Reset
  CarSetModelAndClass(g, At<SavedCar>(AddressOf(locals->car)), model);
  CarDataConstruct(g, reinterpret_cast<game::CarData*>(locals->car_data));    // CarData::CarData
    CarDataFromGarageCar(g, AddressOf(locals->car), AddressOf(locals->car_data));  // CarData::FromGarageCar
  DrawGraph(g, 1042.0f, 500.0f, AddressOf(locals->car_data));
}

// CarList::DrawCarPowerGraph (sub_8224E0E0): the same for a garage car.
void DrawCarGraph(Guest& g, uint32_t car) {
  if (*At<u32_be>(kGraphShown) == 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 1952);
  const uint32_t car_data = frame.Local(80);
  CarDataConstruct(g, At<CarData>(car_data));  // CarData::CarData
    CarDataFromGarageCar(g, car, car_data);  // CarData::FromGarageCar
  DrawGraph(g, 1042.0f, 500.0f, car_data);
}

// The type 2 mode's spec sheet: its pages and data.
constexpr uint32_t kSpecSheetPages = 0x826C7F0C;
constexpr uint32_t kSpecSheetData = 0x826C7F14;
constexpr int32_t kSpecSheetMovie = 9;


// SpecSheet::Update (sub_821B7408): the step, the state its pages asked for,
// and the graph while it's shown.
void UpdateSpecSheet(Guest& g, StateTable* machine) {
  const uint32_t movie = AddressOf(FindMovie(kSpecSheetMovie));
  // A step past the table never finishes (the original calls a word of its frame).
  const bool stepped = StepPages(kSpecSheetPages, [&](int32_t step, u32_be* started) {
    // Step 0 opens the sheet, step 1 closes it (spec_sheet_pages.cpp).
    return step == 0 ? SpecSheetOpen(g, started) : step == 1 && SpecSheetClose(g, started);
  });
  if (!stepped) {
    UiMovieRun(g, At<UiMovie>(movie), 0u);
  }
  SpecSheetData* data = At<SpecSheetData>(*At<u32_be>(kSpecSheetData));
  if (data->next_state != PowerGraphData::kNoState) {
    machine->state = uint32_t(int32_t(data->next_state));
    data->next_state = PowerGraphData::kNoState;
    data = At<SpecSheetData>(*At<u32_be>(kSpecSheetData));
  }
  if (data->graph_shown != 0) {
    DrawGraph(g, 1036.0f, 508.0f, AddressOf(data->car_data));
  }
}

// ---- The power graph screen

// The screen's member: its machine's state, and the movie's load.
struct PowerGraphScreen {
  u32_be vtable;
  StateTable machine;
  u32_be movie_loaded;
  u32_be load_movie;  // OnEnter goes to load movie 9 when set.
};
GUEST_OFFSET(PowerGraphScreen, machine, 4);
GUEST_OFFSET(PowerGraphScreen, movie_loaded, 9612);
GUEST_OFFSET(PowerGraphScreen, load_movie, 9616);

// The member's virtuals: each posts a message to the mode (r4 its dispatcher).
struct PowerGraphScreenSlots {
  static constexpr uint32_t kPostLeave = 1;
  static constexpr uint32_t kPostClosing = 2;
  static constexpr uint32_t kPostClosed = 3;
};

// The screen's blocks (VirtualAlloc'd on entry, freed on leaving).
constexpr uint32_t kGraphPages = 0x8280EEBC;
constexpr uint32_t kGraphMenu = 0x8280EEC0;
constexpr uint32_t kGraphData = 0x8280EEC4;

constexpr int32_t kGraphMovie = 9;

enum GraphState : uint32_t {
  kLoadMovie = 1,
  kOpening = 4,
  kLeaving = 7,
  kClosed = 9,
};

enum GraphPage : int32_t { kButtonsPage = 0, kClosedPage = 1 };
enum GraphStep : int32_t { kOpenStep = 0, kCloseStep = 1 };

constexpr uint32_t kCloseSound = 2;

constexpr uint32_t kMemRelease = 0x8000;

ScreenPages* GraphPages() { return At<ScreenPages>(*At<u32_be>(kGraphPages)); }
PowerGraphData* GraphData() { return At<PowerGraphData>(*At<u32_be>(kGraphData)); }
void SetGraphShown(uint32_t shown) { *At<u32_be>(kGraphShown) = shown; }

// PowerGraphScreen67::OnEnter (sub_8224E158)
void EnterGraphScreen(Guest& g, PowerGraphScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kGraphPages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->page = 0;
  pages->next = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;

  const uint32_t menu_address = AllocPages(g, sizeof(MenuCursor));
  *At<u32_be>(kGraphMenu) = menu_address;
  MenuCursor* menu = At<MenuCursor>(menu_address);
  menu->row = 0;
  menu->previous_row = 0;
  menu->moved = 0;
  menu->first_row = 0;
  menu->last_row = 7;
  menu->wraps = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
  menu->side = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->player = 0;

  const uint32_t data_address = AllocPages(g, sizeof(PowerGraphData));
  *At<u32_be>(kGraphData) = data_address;
  PowerGraphData* data = At<PowerGraphData>(data_address);
  data->movie_ready = 0;
  data->next_state = PowerGraphData::kNoState;
  screen->machine.state = screen->load_movie != 0 ? kLoadMovie : kClosed;
  SetGraphShown(0);
}

// PowerGraphScreen67::WaitForLoad (sub_8224E7E0)
void WaitForGraphMovie(PowerGraphScreen* screen) {
  if (screen->movie_loaded == 0) {
    if (UiMoviesIsLoaded(kGraphMovie)) {
      screen->movie_loaded = 1;
    }
    return;
  }
  GraphData()->movie_ready = 1;
  screen->machine.state = kClosed;
}

// PowerGraphScreen67::Open (sub_8224E270): the open animation, then the
// buttons; back to loading the movie when it isn't loaded.
void OpenGraphScreen(PowerGraphScreen* screen) {
  if (screen->movie_loaded != 0) {
    StartTransition(GraphPages(), kOpenStep, kNoPage, kButtonsPage);
    screen->machine.state = kOpening;
  } else {
    screen->machine.state = kLoadMovie;
  }
  SetGraphShown(0);
}

// PowerGraphScreen67::Leave (sub_8224E2E0)
void LeaveGraphScreen(Guest& g, PowerGraphScreen* screen, uint32_t dispatcher) {
  screen->machine.state = kLeaving;
  UiMoviesDelete(g, kGraphMovie);
  g.CallVirtual(screen, PowerGraphScreenSlots::kPostLeave, dispatcher);
  screen->machine.state = kLeaving;
}

// PowerGraphScreen67::OnLeft (sub_8224DC90)
void FreeGraphScreen(Guest& g) {
  for (uint32_t block : {kGraphPages, kGraphMenu, kGraphData}) {
    memory::FreeVirtual(g, uint32_t(*At<u32_be>(block)), 0u, kMemRelease);  // VirtualFree
  }
  for (uint32_t block : {kGraphPages, kGraphMenu, kGraphData}) {
    *At<u32_be>(block) = 0;
  }
}

// PowerGraphScreen67::MenuPage (sub_8224E328): the buttons that close it by
// the opener's kind (below 3 back and accept, 3 to 5 back and the button that
// opened it, from 6 none).
void GraphButtonsPage(Guest& g, PowerGraphScreen* screen, uint32_t dispatcher) {
  const uint32_t menu = *At<u32_be>(kGraphMenu);
  game::MenuCursorUpdate(g, guest::At<game::MenuCursor>(menu));  // MenuCursor::Update
  auto pressed = [&](uint32_t button) {
    return game::MenuCursorPressed(g,
                                   guest::At<game::MenuCursor>(uint32_t(*At<u32_be>(kGraphMenu))),
                                   button);  // MenuCursor::Pressed
  };
  const uint32_t kind = GraphData()->kind;
  bool close = false;
  if (kind < 3) {
    close = pressed(kMenuCancel) || pressed(kMenuAccept);
  } else if (kind < 6) {
    close = pressed(kMenuCancel) || pressed(163);
  }
  if (!close) {
    return;
  }
  PlayMenuCue(g, kCloseSound);  // MenuSound::Play
  StartTransition(GraphPages(), kCloseStep, kNoPage, kClosedPage);
  g.CallVirtual(screen, PowerGraphScreenSlots::kPostClosing, dispatcher);
}

// PowerGraphScreen67::ClosedPage (sub_8224DD18): back to closed, then the
// owner is told.
void GraphClosedPage(Guest& g, PowerGraphScreen* screen, uint32_t dispatcher) {
  GraphData()->next_state = kClosed;
  g.CallVirtual(screen, PowerGraphScreenSlots::kPostClosed, dispatcher);
}

// PowerGraphScreen67::Draw (sub_8224E400)
void DrawGraphScreen(Guest& g, PowerGraphScreen* screen, uint32_t dispatcher) {
  switch (GraphPages()->page) {
    case kButtonsPage:
      GraphButtonsPage(g, screen, dispatcher);
      break;
    case kClosedPage:
      GraphClosedPage(g, screen, dispatcher);
      break;
  }
}

// UiMovie::SetText: r7 on are the string's arguments (0 where none).
void SetText(Guest& g, UiMovie* movie, int32_t node, uint32_t string, uint64_t argument = 0) {
  UiMovieSetText(g, movie, -1, node, string, argument, 0u, 0u, 0u);
}

constexpr uint32_t kNumberString = 8;

// PowerGraphScreen67::SetPartIcon, SetPartIcon2, SetPartRow and SetPartRow2
// (sub_8224E528, sub_8224E620, sub_8224E580, sub_8224E678): the parts' icons
// in sub-scene 3's groups 0 to 3 and node 9, each a picture's frame.
constexpr int32_t kPartsScene = 3;
constexpr int32_t kNoPart = 10;

void SetIconFrame(MovieNode* node, int32_t frame) {
  reinterpret_cast<MoviePicture*>(node)->texture_entry = uint32_t(frame);
}

void SetPartIcon(int32_t group, int32_t frame) {
  SetIconFrame(UiMovieFindNode(FindMovie(kGraphMovie), kPartsScene, group), frame);
}

// Each of group 3's children: its part's frame, hidden for none. The row is
// read for as many children as the group has (three in the movie): past the
// words SetParts writes, what its frame and its caller's hold.
void SetPartRow(const i32_be* parts) {
  UiMovie* movie = FindMovie(kGraphMovie);
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kPartsScene, 3));
  for (int32_t i = 0; i < group->child_count; i++) {
    const int32_t part = parts[i];
    MovieNode* icon = UiMovieFindNode(movie, kPartsScene, group->first_child + i);
    if (part != kNoPart) {
      SetIconFrame(icon, part);
      icon->visible = 1;
    } else {
      icon->visible = 0;
    }
  }
}

// Group 2's four children take the parts' frames; node 9 shows unless the
// first is none.
void SetPartRow2(const i32_be* parts) {
  UiMovie* movie = FindMovie(kGraphMovie);
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kPartsScene, 2));
  for (int32_t i = 0; i < 4; i++) {
    SetIconFrame(UiMovieFindNode(movie, kPartsScene, group->first_child + i), parts[i]);
  }
  UiMovieFindNode(movie, kPartsScene, 9)->visible = parts[0] != kNoPart ? 1 : 0;
}

// PowerGraphScreen67::SetParts (sub_8224E720): the rows as words in the
// game's frame (the first row's three at +80, the second row's four at +96;
// the word between and those after are left as the stack held them).
void SetParts(Guest& g, const int8_t* parts) {
  guest::StackFrame frame(g.ctx, 144);
  i32_be* first = At<i32_be>(frame.Local(80));
  i32_be* second = At<i32_be>(frame.Local(96));
  for (int i = 0; i < 3; i++) {
    first[i] = parts[2 + i];
  }
  for (int i = 0; i < 4; i++) {
    second[i] = parts[6 + i];
  }
  SetPartIcon(0, parts[1]);
  SetPartRow(first);
  SetPartIcon(1, parts[5]);
  SetPartRow2(second);
}

// PowerGraphScreen67::SetTexts (sub_8224E848): the labels, the car's
// figures, and the parts for kinds 2 and 5.
void SetGraphTexts(Guest& g) {
  UiMovie* movie = FindMovie(kGraphMovie);
  struct Label {
    int32_t node;
    uint32_t string;
  };
  static constexpr Label kLabels[] = {
      {5, 258},  {6, 259},  {7, 260},  {8, 261},  {9, 262},  {23, 263}, {24, 264}, {25, 265},
      {26, 266}, {27, 267}, {28, 268}, {15, 447}, {16, 441}, {17, 448}, {18, 448}, {19, 448},
      {35, 438}, {36, 440}, {37, 450}, {38, 450}, {42, 439}, {43, 449}, {44, 449},
  };
  for (const Label& label : kLabels) {
    SetText(g, movie, label.node, label.string);
  }
  for (int i = 0; i < 5; i++) {
    uint32_t figure = uint32_t(int32_t(GraphData()->figures[i]));
    if (i == 0) {
      figure = uint32_t(units::ShownDistance(double(int32_t(figure))));  // the odometer, km
    } else if (i == 1) {
      figure = units::ShownWeight(figure);
    }
    SetText(g, movie, 10 + i, kNumberString, figure);
  }
  SetText(g, movie, 20, GraphData()->unknown_32 + 1935);
  SetText(g, movie, 21, CarString(CarText::kMaker, int32_t(uint32_t(GraphData()->car))));
  SetText(g, movie, 22, CarString(CarText::kClass, int32_t(uint32_t(GraphData()->car))));
  SetText(g, movie, 29, CarString(CarText::kName, int32_t(uint32_t(GraphData()->car))));
  SetText(g, movie, 30, GraphData()->unknown_36 + 422);
  SetText(g, movie, 31, GraphData()->unknown_40 + 429);
  SetText(g, movie, 32, GraphData()->unknown_44 + 427);
  SetText(g, movie, 33, kNumberString, units::ShownPower(uint32_t(int32_t(GraphData()->unknown_52))));
  const double value = float(units::ShownTorque(float(GraphData()->unknown_60)));
  g.ctx.f1.f64 = value;
  SetText(g, movie, 34, 437, std::bit_cast<uint64_t>(value));
  SetText(g, movie, 39, kNumberString, uint32_t(int32_t(GraphData()->unknown_48)));
  SetText(g, movie, 40, kNumberString, uint32_t(int32_t(GraphData()->unknown_56)));
  SetText(g, movie, 41, kNumberString, uint32_t(int32_t(GraphData()->unknown_64)));

  MovieNode* parts = UiMovieFindNode(movie, -1, 3);
  const uint32_t kind = GraphData()->kind;
  if (kind <= 5) {
    parts->visible = kind == 2 || kind == 5 ? 1 : 0;
  }
  if (parts->visible != 0) {
    SetParts(g, GraphData()->parts);
  }
}

// PowerGraphScreen67::Step0 (sub_8224EC98): the texts and the open
// animation; the graph shows once it ends.
bool GraphOpenStep(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kGraphMovie);
  if (*started == 0) {
    SetGraphTexts(g);
    UiMoviePlay(g, movie, -1, 0, 0u, 0u, 0u, 0u);
    *started = 1;
  }
  if (UiMovieRun(g, movie, 0u) != 0) {
    return false;
  }
  SetGraphShown(1);
  return true;
}

// PowerGraphScreen67::Step1 (sub_8224E488): the close animation, the graph
// hidden.
bool GraphCloseStep(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kGraphMovie);
  if (*started == 0) {
    UiMoviePlay(g, movie, -1, 1, 0u, 0u, 0u, 0u);
    *started = 1;
    SetGraphShown(0);
  }
  return UiMovieRun(g, movie, 0u) == 0;
}

// PowerGraphScreen67::Update (sub_8224ED30): the step, then the state the
// closed page asked for.
void UpdateGraphScreen(Guest& g, PowerGraphScreen* screen) {
  UiMovie* movie = FindMovie(kGraphMovie);
  const bool stepped = StepPages(kGraphPages, [&](int32_t step, u32_be* started) {
    switch (step) {
      case kOpenStep:
        return GraphOpenStep(g, started);
      case kCloseStep:
        return GraphCloseStep(g, started);
    }
    return false;  // Past the table (the original calls a word of its frame).
  });
  if (!stepped) {
    UiMovieRun(g, movie, 0u);
  }
  PowerGraphData* data = GraphData();
  if (data->next_state != PowerGraphData::kNoState) {
    screen->machine.state = uint32_t(int32_t(data->next_state));
    GraphData()->next_state = PowerGraphData::kNoState;
  }
}

}  // namespace
}  // namespace game

using namespace game;

void game::PowerGraphDraw(Guest& g, double x, double y, const CarData* car) {
  g.ctx.fpscr.disableFlushMode();
  DrawPowerGraph(g, x, y, car);
}

#define SBX_POWER_GRAPH_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// Line::RecordFlat: r4 the line, r5 the camera pass, r6 the sort key.
extern "C" GUEST_FUNC(sub_82179558) {
  SBX_POWER_GRAPH_FALLBACK(sub_82179558)
  RecordLine(g, At<GraphLine>(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32);
}

// SpecSheet::Update: r3 the machine.
extern "C" GUEST_FUNC(sub_821B7408) {
  SBX_POWER_GRAPH_FALLBACK(sub_821B7408)
  UpdateSpecSheet(g, At<StateTable>(ctx.r3.u32));
}

// TuningScreen::DrawPowerGraph
void game::TuningScreenDrawPowerGraph(Guest& g, TuningScreen* screen) {
  DrawTuningGraph(g, screen);
}

extern "C" GUEST_FUNC(sub_821DD790) {
  SBX_POWER_GRAPH_FALLBACK(sub_821DD790)
  TuningScreenDrawPowerGraph(g, At<TuningScreen>(ctx.r3.u32));
}

// CarList::DrawEntryPowerGraph: the list's entry.
void game::CarListDrawEntryPowerGraph(Guest& g, CarDealerEntry* entry) { DrawEntryGraph(g, entry); }

extern "C" GUEST_FUNC(sub_8224E050) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E050)
  CarListDrawEntryPowerGraph(g, At<CarDealerEntry>(ctx.r3.u32));
}

// CarList::DrawCarPowerGraph: a garage car.
void game::CarListDrawCarPowerGraph(Guest& g, uint32_t car) { DrawCarGraph(g, car); }

extern "C" GUEST_FUNC(sub_8224E0E0) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E0E0)
  CarListDrawCarPowerGraph(g, ctx.r3.u32);
}

// The member's slots: r4 the mode's dispatcher.
#define SBX_POST_MESSAGE(address, message)                                \
  extern "C" GUEST_FUNC(sub_##address) {                                  \
    SBX_POWER_GRAPH_FALLBACK(sub_##address)                               \
    QueueMessage(At<MessageDispatcher>(ctx.r4.u32), message);             \
  }

SBX_POST_MESSAGE(82235EE8, 4)   // PowerGraphScreen6::PostLeave
SBX_POST_MESSAGE(82235F38, 23)  // PowerGraphScreen6::PostClosing
SBX_POST_MESSAGE(82235F88, 24)  // PowerGraphScreen6::PostClosed
SBX_POST_MESSAGE(82244B58, 3)   // PowerGraphScreen7::PostLeave
SBX_POST_MESSAGE(82244BA8, 20)  // PowerGraphScreen7::PostClosing

#undef SBX_POST_MESSAGE

// The machine's handlers: r3 the member, r4 the mode's dispatcher.

// PowerGraphScreen67::OnLeft
extern "C" GUEST_FUNC(sub_8224DC90) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224DC90)
  FreeGraphScreen(g);
}

// PowerGraphScreen67::Shown
extern "C" GUEST_FUNC(sub_8224DD08) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224DD08)
  SetGraphShown(0);
}

// PowerGraphScreen67::ClosedPage
extern "C" GUEST_FUNC(sub_8224DD18) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224DD18)
  GraphClosedPage(g, At<PowerGraphScreen>(ctx.r3.u32), ctx.r4.u32);
}

// PowerGraphScreen67::OnEnter
extern "C" GUEST_FUNC(sub_8224E158) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E158)
  EnterGraphScreen(g, At<PowerGraphScreen>(ctx.r3.u32));
}

// PowerGraphScreen67::Open
extern "C" GUEST_FUNC(sub_8224E270) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E270)
  OpenGraphScreen(At<PowerGraphScreen>(ctx.r3.u32));
}

// PowerGraphScreen67::Leave
extern "C" GUEST_FUNC(sub_8224E2E0) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E2E0)
  LeaveGraphScreen(g, At<PowerGraphScreen>(ctx.r3.u32), ctx.r4.u32);
}

// PowerGraphScreen67::MenuPage
extern "C" GUEST_FUNC(sub_8224E328) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E328)
  GraphButtonsPage(g, At<PowerGraphScreen>(ctx.r3.u32), ctx.r4.u32);
}

// PowerGraphScreen67::Draw
extern "C" GUEST_FUNC(sub_8224E400) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E400)
  DrawGraphScreen(g, At<PowerGraphScreen>(ctx.r3.u32), ctx.r4.u32);
}

// PowerGraphScreen67::Step1: r4 the started word. Returns 1 when done.
extern "C" GUEST_FUNC(sub_8224E488) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E488)
  ctx.r3.u64 = GraphCloseStep(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// PowerGraphScreen67::WaitForLoad
extern "C" GUEST_FUNC(sub_8224E7E0) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E7E0)
  WaitForGraphMovie(At<PowerGraphScreen>(ctx.r3.u32));
}

// PowerGraphScreen67::Step0: r4 the started word. Returns 1 when done.
extern "C" GUEST_FUNC(sub_8224EC98) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224EC98)
  ctx.r3.u64 = GraphOpenStep(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// PowerGraphScreen67::Update
extern "C" GUEST_FUNC(sub_8224ED30) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224ED30)
  UpdateGraphScreen(g, At<PowerGraphScreen>(ctx.r3.u32));
}

// PowerGraphScreen67::SetPartIcon: r4 the frame (group 0).
extern "C" GUEST_FUNC(sub_8224E528) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E528)
  SetPartIcon(0, ctx.r4.s32);
}

// PowerGraphScreen67::SetPartIcon2: r4 the frame (group 1).
extern "C" GUEST_FUNC(sub_8224E620) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E620)
  SetPartIcon(1, ctx.r4.s32);
}

// PowerGraphScreen67::SetPartRow2: r4 the row's words.
extern "C" GUEST_FUNC(sub_8224E678) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E678)
  SetPartRow2(At<i32_be>(ctx.r4.u32));
}

// PowerGraphScreen67::SetPartRow: r4 the row's words.
extern "C" GUEST_FUNC(sub_8224E580) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E580)
  SetPartRow(At<i32_be>(ctx.r4.u32));
}

// PowerGraphScreen67::SetParts: r4 the parts' bytes.
extern "C" GUEST_FUNC(sub_8224E720) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E720)
  SetParts(g, At<int8_t>(ctx.r4.u32));
}

// PowerGraphScreen67::SetTexts
extern "C" GUEST_FUNC(sub_8224E848) {
  SBX_POWER_GRAPH_FALLBACK(sub_8224E848)
  SetGraphTexts(g);
}
