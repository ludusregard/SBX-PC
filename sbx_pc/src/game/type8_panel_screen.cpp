// The type 8 mode's panel screen: both players' car
// pick, built as the type 6 and 7 panel screens with a player's panels each.

#include "game/archive.h"
#include "game/car_entry_lists.h"
#include "game/car_screens.h"
#include "game/career.h"
#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/screen_constructors.h"
#include "game/type67_screens.h"
#include "game/type8_mode.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/mode_tick.h"
#include "game/car_makers.h"
#include "game/save_data.h"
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


constexpr uint32_t kPanelMovie = 4;
constexpr uint32_t kPanelAsset = 22585;
constexpr uint32_t kQuestionMovie = 16;
constexpr uint32_t kGroupOpened = 0x8280EEB8;  // Set by SingleGroup's fade in.
constexpr uint32_t kNodeVtable = 0x82000A40;
constexpr uint32_t kPanelVtable = 0x82010804;
constexpr uint32_t kPanelGroup8Vtable = 0x82010800;
constexpr uint32_t kPanel8CVtable = 0x82010808;

struct PanelMessage {
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kBackToMenu = 6;
  static constexpr uint32_t kAsk = 7;
  static constexpr uint32_t kLoadSave = 29;  // The save screen's two-player load.
};

enum PanelPage : int32_t { kListsPage = 0, kQuestionPage = 1, kLeavingPage = 2 };
constexpr uint32_t kWaitingState = 9;

UiMovie* GroupMovie(Guest& g, PanelGroup8* group) {
  return game::PanelGroupMovie(guest::At<game::PanelGroup>(guest::AddressOf(group)));  // PanelGroup::Movie
}

// ---- The panels

// PanelGroup8::PanelGroup8 (sub_82238070)
void ConstructPanelGroup8(PanelGroup8* group, uint32_t movie) {
  ConstructPanelGroupBase(&group->group);
  group->group.unknown_4 = movie;
  group->group.words[1] = 10;
  group->group.vtable = kPanelGroup8Vtable;
  group->group.words[6] = 0;
}

// Panel8F::Panel8F (sub_822380D0)
void ConstructPanel8F(Guest& g, Panel8F* panel, uint32_t player, uint32_t group) {
  ConstructPanelFBase(reinterpret_cast<PanelF*>(panel));  // PanelFBase::PanelFBase
  PanelF& p = panel->panel;
  i32_be* w = p.words;
  panel->player = player;
  p.unknown_4 = group;
  p.vtable = kPanelVtable;
  w[3] = 11;
  w[16] = 1;
  w[17] = 0;
  w[5] = 5;
  w[6] = 6;
  w[4] = 0;
  w[7] = 7;
  w[15] = 4;
  w[23] = 369;
  w[25] = 354;
  w[26] = 358;
  w[1] = 5;
  w[2] = 4;
  const bool second = player >= 1;
  w[0] = second ? 7 : 6;
  w[18] = second ? 186 : 15;
  w[20] = second ? 197 : 26;
  w[19] = second ? 196 : 25;
  w[24] = second ? 183 : 12;
}

// Panel8E::Panel8E (sub_822381B8)
void ConstructPanel8E(Guest& g, Panel8E* panel, uint32_t player, uint32_t group) {
  ConstructPanelEBase(reinterpret_cast<PanelE*>(panel));  // PanelEBase::PanelEBase
  PanelE& p = panel->panel;
  i32_be* w = p.words;  // From +8.
  panel->player = player;
  p.unknown_0 = group;
  p.unknown_4 = 3;
  w[3] = 1;
  w[5] = 3;
  w[4] = 2;
  w[13] = 4;
  w[28] = 3;
  w[29] = 5;
  w[30] = 6;
  w[31] = 7;
  w[2] = 7;
  w[34] = 6;
  const bool second = player >= 1;
  w[1] = second ? 7 : 6;
  w[14] = second ? 186 : 15;
  w[15] = second ? 196 : 25;
  w[16] = second ? 197 : 26;
  w[17] = second ? 348 : 177;
  w[21] = second ? 236 : 65;
  w[25] = second ? 342 : 171;
  w[24] = second ? 341 : 170;
  w[23] = second ? 241 : 70;
  w[22] = second ? 240 : 69;
  w[35] = 12;
  w[20] = second ? 351 : 180;
}

// Panel8C::Panel8C (sub_822382D8)
void ConstructPanel8C(Guest& g, Panel8C* panel, uint32_t player, uint32_t group) {
  ConstructPanelCBase(reinterpret_cast<PanelC*>(panel));  // PanelCBase::PanelCBase
  PanelC& p = panel->panel;
  i32_be* w = p.words;  // From +8.
  struct Node {
    int index;
    int32_t value;
  };
  constexpr Node kNodes[] = {
      {6, 11},  {41, 13}, {40, 16}, {43, 25}, {47, 11}, {32, 10}, {46, 14}, {49, 18},
      {50, 23}, {52, 15}, {34, 5},  {51, 24}, {38, 10}, {53, 12}, {54, 20}, {55, 26},
      {56, 22}, {58, 21}, {33, 8},  {31, 6},  {42, 19}, {44, 9},  {48, 17}, {57, 28},
      {59, 27}, {66, 4},  {36, 0},  {12, -1}, {3, 9},   {37, 8}};
  w[1] = int32_t(group);
  panel->player = player;
  p.vtable = kPanel8CVtable;
  p.unknown_4 = 0;
  for (const Node& node : kNodes) {
    w[node.index] = node.value;
  }
  p.unknown_276[0] = 123;
  p.unknown_276[1] = 112;
  const bool second = player >= 1;
  w[7] = second ? 17 : 19;
  w[2] = second ? 7 : 6;
  w[4] = second ? 3 : 2;
  w[8] = second ? 349 : 178;
  w[15] = second ? 245 : 74;
  w[10] = second ? 352 : 181;
  w[9] = second ? 365 : 367;
  w[11] = second ? 366 : 368;
  w[16] = second ? 246 : 75;
  w[25] = second ? 255 : 84;
  w[13] = second ? 344 : 173;
  w[26] = second ? 256 : 85;
  w[28] = second ? 373 : 372;
  w[14] = second ? 343 : 172;
  w[27] = second ? 371 : 370;
}

// Panel8C::ShowArrows (sub_822384F8)
void ShowPanel8CArrows(Guest& g, Panel8C* panel, bool show) {
  const int32_t node = panel->panel.words[37];
  if (node < 0) {
    return;
  }
  UiMovie* movie = game::PanelGroupMovie(guest::At<game::PanelGroup>(uint32_t(panel->panel.words[1])));
  const int32_t scene = panel->panel.words[2];
  if (show) {
    UiMovieShowNode(movie, scene, int32_t(panel->panel.words[37]));  // UiMovie::ShowNode
  } else {
    UiMovieHideNode(movie, scene, int32_t(panel->panel.words[37]));  // UiMovie::HideNode
  }
}

// Panel8D::Panel8D (sub_82238560)
void ConstructPanel8D(Guest& g, Panel8D* panel, uint32_t player, uint32_t group) {
  ConstructPanelDBase(reinterpret_cast<PanelD*>(panel));  // PanelDBase::PanelDBase
  PanelD& p = panel->panel;
  i32_be* w = p.words;  // From +8.
  panel->player = player;
  p.unknown_4 = group;
  w[15] = 1;
  w[14] = 0;
  w[18] = 2;
  w[17] = 17;
  p.vtable = kPanelVtable;
  w[1] = 11;
  w[13] = 10;
  w[16] = 16;
  const bool second = player >= 1;
  w[0] = second ? 7 : 6;
  w[2] = second ? 350 : 179;
  w[4] = second ? 328 : 157;
  w[3] = second ? 353 : 182;
  w[12] = second ? 346 : 175;
  w[11] = second ? 345 : 174;
  w[8] = second ? 340 : 169;
  w[7] = second ? 339 : 168;
  w[6] = second ? 338 : 167;
  w[5] = second ? 337 : 166;
}

// ConfirmPanel8::ConfirmPanel8 (sub_82238668)
void ConstructConfirmPanel8(Guest& g, ConfirmPanel8* panel, uint32_t player, uint32_t group) {
  ConstructConfirmPanel(
      reinterpret_cast<ConfirmPanel*>(panel));  // ConfirmPanelBase::ConfirmPanelBase
  panel->player = player;
  panel->group = group;
  panel->words[3] = 3;
  panel->vtable = kNodeVtable;
  const bool second = player >= 1;
  panel->words[0] = second ? 1 : 0;
  panel->words[1] = second ? 7 : 6;
  panel->words[2] = 2;
  panel->words[6] = second ? 5 : 2;
  panel->words[5] = second ? 4 : 1;
  panel->words[4] = second ? 375 : 374;
}

using game::memory::DeleteIfFlagged;

// ---- Type8PanelScreen

// Type8PanelScreen::Type8PanelScreen (sub_82236B50)
void ConstructPanelScreen(Guest& g, Type8PanelScreen* screen) {
  ConstructMachineScreen(g,
                         reinterpret_cast<MachineScreen*>(screen));  // MachineScreen::MachineScreen
  const uint32_t group = AddressOf(&screen->group);
  screen->screen.vtable = Type8PanelScreen::kVtable;
  for (uint32_t player = 0; player < 2; player++) {
    Type8PanelScreen::Player& panels = screen->players[player];
    ConstructPanel8F(g, &panels.f, player, group);
    ConstructPanel8E(g, &panels.e, player, group);
    ConstructPanel8C(g, &panels.c, player, group);
    ConstructPanel8D(g, &panels.d, player, group);
    ConstructConfirmPanel8(g, &panels.confirm, player, group);
  }
  ConstructPanelGroup8(&screen->group, kPanelMovie);
  {
    // The original's frame (its last four arguments were on the stack).
    guest::StackFrame frame(g.ctx, 224);
    Type8PanelScreen::Player* p = screen->players;
    game::PairPanels panels[2];
    for (int i = 0; i < 2; i++) {
      panels[i] = {AddressOf(&p[i].f), AddressOf(&p[i].e), AddressOf(&p[i].d), AddressOf(&p[i].c),
                   AddressOf(&p[i].confirm)};
    }
    game::ConstructPanelSetPair(g, reinterpret_cast<game::PanelSetPair*>(&screen->car_lists_vtable),
                                panels, group);  // PanelSetPair::PanelSetPair
  }
  game::SingleGroupConstruct(guest::At<game::GroupPair>(guest::AddressOf(&screen->holder)), group);  // SingleGroup::SingleGroup
  screen->group.scene = 11;
  screen->group.first_node = 4;
  screen->screen.car_list = AddressOf(&screen->car_lists_vtable);
  screen->screen.groups = AddressOf(&screen->holder);
  screen->screen.unknown_9652 = 1;
  screen->group.opening_animation = 376;
  screen->group.loop_animation = 354;
  screen->car_lists[0].menu.unknown_60 = 0;
  screen->car_lists[1].menu.unknown_60 = 1;
  for (PanelSet& set : screen->car_lists) {
    set.rows_shown = 0;
    set.unknown_1920 = 0;
  }
  constexpr int32_t kListNodes[2][3] = {{360, 359, 361}, {363, 362, 364}};
  for (uint32_t player = 0; player < 2; player++) {
    for (uint32_t i = 0; i < 3; i++) {
      screen->car_lists[player].unknown_1956[1 + i] = kListNodes[player][i];
    }
  }
  screen->opened = 0;
  screen->save_loaded = 0;
  screen->faded_in = 0;
  screen->asks_quit = 0;
  screen->page = kListsPage;
  screen->answer = -1;
  screen->unknown_15248 = 0;
}

// Type8PanelScreen::~Type8PanelScreen (sub_822367C8)
void DestroyPanelScreen(Guest& g, Type8PanelScreen* screen) {
  screen->screen.vtable = Type8PanelScreen::kVtable;
  game::GroupPairDestroy(guest::At<game::GroupPair>(guest::AddressOf(&screen->holder)));  // SingleGroup::~SingleGroup
  DestructPanelSetPair(g, reinterpret_cast<PanelSetPair*>(
                              &screen->car_lists_vtable));  // PanelSetPair::~PanelSetPair
  DestructPanelGroupBase(
      g, reinterpret_cast<NodeBase*>(&screen->group));  // PanelGroupBase::~PanelGroupBase
  for (int player = 1; player >= 0; player--) {
    Type8PanelScreen::Player& panels = screen->players[player];
    panels.confirm.vtable = kNodeVtable;
    DestructListNode(&panels.d);                                 // PanelD::~PanelD
    DestructCarPanelBase(reinterpret_cast<PanelC*>(&panels.c));  // PanelCBase::~PanelCBase
    game::crt::EmptyFunction();  // (PanelE's destructor does nothing)
    DestructListNode(&panels.f);
  }
  game::MachineScreenDestroy(guest::At<game::MachineScreen>(guest::AddressOf(screen)));  // MachineScreen::~MachineScreen
}

// Type8PanelScreen::InitWords (sub_82236880)
void InitPanelScreenWords(Type8PanelScreen* screen) {
  for (PanelSet& set : screen->car_lists) {
    set.rows_shown = 3;
    set.colors_shown = 4;
  }
}

// Type8PanelScreen::FadeInGroup (sub_822368C8): once the mode has loaded,
// the group's opening played and its loop started.
void FadeInPanelGroup(Guest& g, Type8PanelScreen* screen) {
  if (screen->opened == 0 || screen->faded_in != 0) {
    return;
  }
  game::PanelFadeIn(kType8FadeInPasses);  // SingleGroup::FadeIn
  UiMovie* movie = GroupMovie(g, &screen->group);
  UiMovieFinishNamed(g, movie, screen->group.opening_animation);
  PlayNamed(g, movie, screen->group.opening_animation, 1, 0, 1);
  if (UiMovieIsNamedActive(movie, int32_t(screen->group.loop_animation)) == 0) {  // IsNamedActive
    PlayNamed(g, movie, screen->group.loop_animation, 1, 0, 1);
    LoopNamed(movie, screen->group.loop_animation);
  }
  screen->faded_in = 1;
}

// Type8PanelScreen::ShowPlayerNodes (sub_822369D0): the frame's arrows and
// the question's nodes, as Type8Screen0::ShowPage.
void ShowPanelNodes(Guest& g, Type8PanelScreen* screen, bool with_arrows, bool with_question) {
  PanelGroup8& group = screen->group;
  UiMovie* movie = GroupMovie(g, &group);
  auto hide = [&](int32_t scene, int32_t node) { UiMovieHideNode(movie, scene, node); };
  auto show = [&](int32_t scene, int32_t node) { UiMovieShowNode(movie, scene, node); };
  auto texture = [&](int32_t node, uint32_t entry) {
    UiMovieSetNodeTexture(movie, int32_t(group.scene), node, entry);  // UiMovie::SetNodeTexture
  };
  if (!with_arrows && !with_question) {
    hide(-1, group.scene);
  } else {
    show(-1, group.scene);
  }
  if (with_arrows) {
    show(group.scene, group.first_node);
    show(group.scene, group.first_node + 1);
    texture(group.first_node, 0);
    texture(group.first_node + 1, 0);
  } else {
    hide(group.scene, group.first_node);
    hide(group.scene, group.first_node + 1);
  }
  if (with_question) {
    show(group.scene, group.first_node + 2);
    show(group.scene, group.first_node + 3);
    texture(group.first_node + 2, 1);
    texture(group.first_node + 3, 1);
  } else {
    hide(group.scene, group.first_node + 2);
    hide(group.scene, group.first_node + 3);
  }
  hide(group.scene, group.first_node + 4);
  hide(group.scene, group.first_node + 5);
}

// Type8PanelScreen::Show (sub_82236D88)
void ShowPanelScreen(Guest& g, Type8PanelScreen* screen, uint32_t dispatcher) {
  game::PanelScreenShow(g, guest::At<game::PanelScreen>(guest::AddressOf(screen)));  // PanelScreen::Show
  if (screen->asks_quit == 0) {
    ScreenFadesFadeIn(kType8FadeInPasses, 0, 0, 0, 0);
  }
  ShowPanelNodes(g, screen, false, false);
}

// Type8PanelScreen::OnDialogClosed (sub_82236DF0): yes fades out to leave.
void PanelDialogClosed(Guest& g, Type8PanelScreen* screen) {
  if (screen->answer != 0) {
    screen->page = kListsPage;
  } else {
    ScreenFadesFadeOut(kType8FadeOutPasses, 0, 0, 0, 0);
    screen->page = kLeavingPage;
  }
  ShowPanelNodes(g, screen, false, false);
}

// Type8PanelScreen::UpdateOpening (sub_82236E60): the group opened; unless
// coming back from the race, the save screen loads the two-player block.
void UpdatePanelOpening(Guest& g, Type8PanelScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->opened == 0) {
    return;
  }
  ShowPanelNodes(g, screen, true, false);
  g.CallVirtual(&screen->holder, SingleGroup::kOpenSlot);
  g.CallVirtual(&screen->holder, SingleGroup::kStepSlot);
  if (screen->save_loaded != 0) {
    return;
  }
  UiMovie* movie = GroupMovie(g, &screen->group);
  if (UiMovieIsNamedActive(movie, int32_t(screen->group.opening_animation)) != 0 ||
      *At<u32_be>(kGroupOpened) != 0) {
    return;
  }
  if (*At<u32_be>(kType8ModeBefore) == ModeTypes::kRace) {
    screen->screen.machine.state = kWaitingState;
    screen->asks_quit = 0;
    return;
  }
  QueueMessage(dispatcher, PanelMessage::kLoadSave);
  screen->save_loaded = 1;
  screen->asks_quit = 1;
}

// Type8PanelScreen::Leave (sub_82236F70): once faded out, back to the first
// screen (or the mode's leave message after the save screen).
void LeavePanelScreen(Type8PanelScreen* screen, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  if (screen->asks_quit != 0) {
    QueueMessage(dispatcher, PanelMessage::kLeave);
  } else {
    screen->screen.machine.state = kWaitingState;
    QueueMessage(dispatcher, PanelMessage::kBackToMenu);
  }
  screen->page = kListsPage;
}

// Type8PanelScreen::AskQuit (sub_82237000)
void AskPanelQuit(Guest& g, Type8PanelScreen* screen, MessageDispatcher* dispatcher,
                  uint32_t player) {
  UiMovie* movie = FindMovie(kQuestionMovie);
  SetSceneText(g, movie, -1, 0, 27);
  SetSceneText(g, movie, 1, 3, 2);
  SetSceneText(g, movie, 1, 4, 3);
  movie->cursor = 1;
  *At<u32_be>(kType8AskingPlayer) = player;
  QueueMessage(dispatcher, PanelMessage::kAsk);
  screen->page = kQuestionPage;
  screen->answer = -1;
}

// Type8PanelScreen::PickCar (sub_822370E8): each player's pick copied into
// their garage car (a garage car whole; a dealer's car by its model), then
// the screen fades out.
void PickCars(Guest& g, Type8PanelScreen* screen) {
  for (uint32_t player = 0; player < 2; player++) {
    PanelSet& set = screen->car_lists[player];
    GarageCar* car = Element<GarageCar>(kGarageCars, player);
    const uint32_t row = uint32_t(set.first_row) + uint32_t(set.row);
    const uint32_t entry = car_entry_lists::Entry(uint32_t(set.current_list), 128, row);  // past 128: the extension
    const uint32_t car_id = At<CarDealerEntry>(entry)->car_id;
    GarageCarReset(g, car);  // GarageCar::Reset
    const uint32_t tab = set.unknown_232;
    if (tab == 2) {
      // The player's garage in the two-player block.
      const uint32_t block = TwoPlayerBlock();  // SaveData::TwoPlayerBlock
      TwoPlayerSave* two = At<TwoPlayerSave>(block);
      SaveData* save = At<SaveData>(AddressOf(two->players[player]));
      renderer::Memcpy(g, AddressOf(car), AddressOf(&save->garage.CarAt(row)),
                       uint32_t(sizeof(SavedCar)));  // memcpy
      car->from_garage = 1;
    } else if (tab < 2) {
      const int16_t picked = int16_t(set.unknown_248 + set.unknown_244);
      CarSetModelAndClass(g, At<SavedCar>(AddressOf(car)), car_id);
      // The car record's picked entry, the one before and the first.
      Car* record = reinterpret_cast<Car*>(car->car);
      if (uint16_t(record->unknown_4) == 0xFFFF) {
        record->unknown_4 = picked;
      }
      const uint16_t previous = record->unknown_0;
      record->unknown_0 = uint16_t(picked);
      car->from_garage = 0;
      record->unknown_2 = previous;
    }
  }
  ScreenFadesFadeOut(kType8FadeOutPasses, 0, 0, 0, 0);
  screen->asks_quit = 0;
  screen->page = kLeavingPage;
}

// Type8PanelScreen::DrawList (sub_82237228): the lists; a player backing out
// asks to quit (or fades out before the save was loaded).
void DrawPanelLists(Guest& g, Type8PanelScreen* screen, MessageDispatcher* dispatcher) {
  game::PanelScreenDrawList(g, guest::At<game::PanelScreen>(guest::AddressOf(screen)), dispatcher);  // PanelScreen::DrawList
  for (uint32_t player = 0; player < 2; player++) {
    if (screen->car_lists[player].backed_out == 0) {
      continue;
    }
    if (screen->asks_quit != 0) {
      AskPanelQuit(g, screen, dispatcher, player);
      ShowPanelNodes(g, screen, true, true);
    } else {
      ScreenFadesFadeOut(kType8FadeOutPasses, 0, 0, 0, 0);
      screen->page = kLeavingPage;
    }
    return;
  }
}

// Type8PanelScreen::Draw (sub_822372D8)
void DrawPanelScreen(Guest& g, Type8PanelScreen* screen, MessageDispatcher* dispatcher) {
  switch (int32_t(screen->page)) {
    case kListsPage:
      DrawPanelLists(g, screen, dispatcher);
      break;
    case kLeavingPage:
      LeavePanelScreen(screen, dispatcher);
      break;
    default:
      break;
  }
}

}  // namespace

// Type8PanelScreen::InitMachine (sub_822372F8): the shared panel handlers
// and the screen's own.
void InitType8PanelScreen(Guest& g, Type8PanelScreen* screen) {
  constexpr Transition kTransitions[] = {
      {0, 1, 0x822478A8, 0},   // PanelScreen::OnEnter
      {1, 1, 0x82246888, 2},   // PanelScreen::OpenMovie
      {2, 1, 0x82247918, 0},   // PanelScreen::WaitForMovie
      {3, 1, 0x822368C8, 0},   // FadeInGroup
      {3, 0, 0x82236E60, 0},   // UpdateOpening
      {3, 2, 0x822368B8, 0},   // OnMessage2
      {3, 31, 0x82236990, 4},  // OnSaveLoaded
      {5, 20, 0x82246998, 8},
      {8, 3, 0x8224E2D0, 0},   // Screen::Wait
      {9, 19, 0x82247988, 0},
      {4, 1, 0x82236D88, 5},   // Show
      {5, 1, 0x822372D8, 0},   // Draw
      {5, 0, 0x82246800, 0},   // PanelScreen::Update
      {5, 28, 0x822469B0, 0},
      {5, 11, Transition::kDoNothing, 0},
      {5, 9, 0x822369A0, 0},   // OnAnswer0
      {5, 10, 0x822369B0, 0},  // OnAnswer1
      {5, 12, 0x822369C0, 0},  // OnAnswer2
      {5, 13, 0x82236DF0, 0},  // OnDialogClosed
      {3, 4, 0x822479C8, 0},   // PanelScreen::Leave
      {5, 4, 0x822479C8, 0},
      {9, 4, 0x822479C8, 0},
      {7, 4, 0x822466C0, 6},
      {10, 4, 0x822479C8, 0},
  };
  constexpr FunctorSlots kSlots[] = {
      {836, 868},  {164, 932},  {676, 1444}, {228, 996},  {548, 1316}, {292, 1060},
      {804, 1572}, {356, 1124}, {612, 1380}, {420, 1188}, {740, 1508}, {484, 1252},
      {132, 900},  {196, 964},  {260, 1028}, {324, 1092}, {388, 1156}, {452, 1220},
      {516, 1284}, {580, 1348}, {644, 1412}, {708, 1476}, {772, 1540}, {100, 1604}};
  static_assert(std::size(kTransitions) == std::size(kSlots));
  AddAdjustedTransitionsOnFrame(g, &screen->screen.machine, AddressOf(screen), kTransitions,
                                kSlots, std::size(kTransitions), 1712);
}

}  // namespace game

using namespace game;

#define SBX_TYPE8_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();         \
  Guest g(ctx, base);

namespace {
Type8PanelScreen* ScreenAt(uint32_t screen) { return At<Type8PanelScreen>(screen); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// ---- Type8PanelScreen: r3 the screen, r4 the dispatcher.

void game::Type8PanelScreenDestroy(Guest& g,
                                   Type8PanelScreen* screen) { DestroyPanelScreen(g, screen); }

extern "C" GUEST_FUNC(sub_822367C8) {
  SBX_TYPE8_FALLBACK(sub_822367C8)
  game::Type8PanelScreenDestroy(g, ScreenAt(ctx.r3.u32));
}

// Type8PanelScreen::IsLoaded
extern "C" GUEST_FUNC(sub_82236878) {
  SBX_TYPE8_FALLBACK(sub_82236878)
  ctx.r3.u64 = UiMoviesIsLoaded(kPanelMovie);
}

extern "C" GUEST_FUNC(sub_82236880) {
  SBX_TYPE8_FALLBACK(sub_82236880)
  InitPanelScreenWords(ScreenAt(ctx.r3.u32));
}

// Type8PanelScreen::OpenMovies
extern "C" GUEST_FUNC(sub_822368A0) {
  SBX_TYPE8_FALLBACK(sub_822368A0)
  ctx.r3.u64 = UiMoviesOpen(g, kPanelMovie, kPanelAsset);
}

// Type8PanelScreen::DeleteMovies
extern "C" GUEST_FUNC(sub_822368B0) {
  SBX_TYPE8_FALLBACK(sub_822368B0)
  DeleteMovie(g, kPanelMovie);
}

// Type8PanelScreen::OnMessage2: the mode has loaded.
extern "C" GUEST_FUNC(sub_822368B8) {
  SBX_TYPE8_FALLBACK(sub_822368B8)
  ScreenAt(ctx.r3.u32)->opened = 1;
}

extern "C" GUEST_FUNC(sub_822368C8) {
  SBX_TYPE8_FALLBACK(sub_822368C8)
  FadeInPanelGroup(g, ScreenAt(ctx.r3.u32));
}

// Type8PanelScreen::OnSaveLoaded
extern "C" GUEST_FUNC(sub_82236990) {
  SBX_TYPE8_FALLBACK(sub_82236990)
  ScreenAt(ctx.r3.u32)->save_loaded = 0;
}

// Type8PanelScreen::OnAnswer0 to 2: the question's answer.
extern "C" GUEST_FUNC(sub_822369A0) {
  SBX_TYPE8_FALLBACK(sub_822369A0)
  ScreenAt(ctx.r3.u32)->answer = 0;
}

extern "C" GUEST_FUNC(sub_822369B0) {
  SBX_TYPE8_FALLBACK(sub_822369B0)
  ScreenAt(ctx.r3.u32)->answer = 1;
}

extern "C" GUEST_FUNC(sub_822369C0) {
  SBX_TYPE8_FALLBACK(sub_822369C0)
  ScreenAt(ctx.r3.u32)->answer = 2;
}

// Type8PanelScreen::ShowPlayerNodes: r4 the arrows, r5 the question.
extern "C" GUEST_FUNC(sub_822369D0) {
  SBX_TYPE8_FALLBACK(sub_822369D0)
  ShowPanelNodes(g, ScreenAt(ctx.r3.u32), ctx.r4.u32 != 0, ctx.r5.u32 != 0);
}

game::Type8PanelScreen* game::Type8PanelScreenConstruct(Guest& g, Type8PanelScreen* screen) {
  ConstructPanelScreen(g, screen);
  return screen;
}

extern "C" GUEST_FUNC(sub_82236B50) {
  SBX_TYPE8_FALLBACK(sub_82236B50)
  ctx.r3.u64 = AddressOf(game::Type8PanelScreenConstruct(g, ScreenAt(ctx.r3.u32)));
}

// Type8PanelScreen::DeletingDestructor
extern "C" GUEST_FUNC(sub_82236D38) {
  SBX_TYPE8_FALLBACK(sub_82236D38)
  const uint32_t screen = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyPanelScreen(g, ScreenAt(screen));
  ctx.r3.u64 = DeleteIfFlagged(g, screen, flags);
}

extern "C" GUEST_FUNC(sub_82236D88) {
  SBX_TYPE8_FALLBACK(sub_82236D88)
  ShowPanelScreen(g, ScreenAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82236DF0) {
  SBX_TYPE8_FALLBACK(sub_82236DF0)
  PanelDialogClosed(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82236E60) {
  SBX_TYPE8_FALLBACK(sub_82236E60)
  UpdatePanelOpening(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82236F70) {
  SBX_TYPE8_FALLBACK(sub_82236F70)
  LeavePanelScreen(ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

// Type8PanelScreen::AskQuit: r5 the asking player.
extern "C" GUEST_FUNC(sub_82237000) {
  SBX_TYPE8_FALLBACK(sub_82237000)
  AskPanelQuit(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32), ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_822370E8) {
  SBX_TYPE8_FALLBACK(sub_822370E8)
  PickCars(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82237228) {
  SBX_TYPE8_FALLBACK(sub_82237228)
  DrawPanelLists(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822372D8) {
  SBX_TYPE8_FALLBACK(sub_822372D8)
  DrawPanelScreen(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822372F8) {
  SBX_TYPE8_FALLBACK(sub_822372F8)
  InitType8PanelScreen(g, ScreenAt(ctx.r3.u32));
}

// ---- The panels: r3 the panel, r4 the player, r5 the panel group.

extern "C" GUEST_FUNC(sub_82238070) {
  SBX_TYPE8_FALLBACK(sub_82238070)
  ConstructPanelGroup8(At<PanelGroup8>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822380D0) {
  SBX_TYPE8_FALLBACK(sub_822380D0)
  const uint32_t panel = ctx.r3.u32;
  ConstructPanel8F(g, At<Panel8F>(panel), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_822381B8) {
  SBX_TYPE8_FALLBACK(sub_822381B8)
  const uint32_t panel = ctx.r3.u32;
  ConstructPanel8E(g, At<Panel8E>(panel), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_822382D8) {
  SBX_TYPE8_FALLBACK(sub_822382D8)
  const uint32_t panel = ctx.r3.u32;
  ConstructPanel8C(g, At<Panel8C>(panel), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = panel;
}

// Panel8C::SetStats: PanelCBase's (r4 passed on).
extern "C" GUEST_FUNC(sub_822384F0) {
  SBX_TYPE8_FALLBACK(sub_822384F0)
  game::Panel6CSetStats(g, At<game::PanelC>(ctx.r3.u32), At<game::CarStats>(ctx.r4.u32));
}

// Panel8C::ShowArrows: r4 shown.
extern "C" GUEST_FUNC(sub_822384F8) {
  SBX_TYPE8_FALLBACK(sub_822384F8)
  ShowPanel8CArrows(g, At<Panel8C>(ctx.r3.u32), ctx.r4.u32 != 0);
}

extern "C" GUEST_FUNC(sub_82238560) {
  SBX_TYPE8_FALLBACK(sub_82238560)
  const uint32_t panel = ctx.r3.u32;
  ConstructPanel8D(g, At<Panel8D>(panel), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_82238668) {
  SBX_TYPE8_FALLBACK(sub_82238668)
  const uint32_t panel = ctx.r3.u32;
  ConstructConfirmPanel8(g, At<ConfirmPanel8>(panel), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = panel;
}

// PanelGroup8::DeletingDestructor: PanelGroupBase's destructor.
extern "C" GUEST_FUNC(sub_82238708) {
  SBX_TYPE8_FALLBACK(sub_82238708)
  const uint32_t group = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestructPanelGroupBase(g, At<NodeBase>(group));  // PanelGroupBase::~PanelGroupBase
  ctx.r3.u64 = DeleteIfFlagged(g, group, flags);
}

// Panel8C::DeletingDestructor: PanelCBase's destructor.
extern "C" GUEST_FUNC(sub_822387A8) {
  SBX_TYPE8_FALLBACK(sub_822387A8)
  const uint32_t panel = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestructCarPanelBase(At<PanelC>(panel));  // PanelCBase::~PanelCBase
  ctx.r3.u64 = DeleteIfFlagged(g, panel, flags);
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_822372F4) {
  SBX_TYPE8_FALLBACK(sub_822372F4)
  (void)g;
}
