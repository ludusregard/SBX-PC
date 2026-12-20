// The type 6 and 7 modes' panel screens (the car pick over the car list) and
// their panel groups. The car list itself (PanelSet)
// is called through its vtable.

#include "game/car_screens.h"
#include "game/career.h"
#include "game/car_makers.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/type67_screens.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "renderer/buffers.h"

#include <utility>

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

// Set by PanelFade::In, cleared once screen fade layer 0 has finished.
constexpr uint32_t kPanelFadePending = 0x8280EEB8;

constexpr uint32_t kPanelGroupVtable = 0x82010630;
constexpr uint32_t kGroupHolderVtable = 0x82010D14;
constexpr uint32_t kSingleGroupVtable = 0x82010D54;
constexpr uint32_t kMachineScreenBaseVtable = 0x82010E18;
constexpr uint32_t kType6PanelScreenVtable = 0x820105D8;
constexpr uint32_t kType7PanelScreenVtable = 0x82010B48;

// The quit dialog's movie and its strings.
constexpr uint32_t kDialogMovie = 16;
constexpr uint32_t kQuitTitle = 27;
constexpr uint32_t kYesText = 2;
constexpr uint32_t kNoText = 3;

// The panel screens' groups' movies and their files.
constexpr uint32_t kGroupMovieA = 4;
constexpr uint32_t kGroupMovieB = 28;
constexpr uint32_t kType7GroupAssets[] = {22570, 22571};

// Messages (type 6, type 7).
struct PanelMessages {
  uint32_t ask_quit;
  uint32_t back;
  uint32_t power_graph;
};
constexpr PanelMessages kType6Messages = {7, 6, 21};
constexpr PanelMessages kType7Messages = {6, 5, 18};

constexpr uint32_t kOpenState = 1;
constexpr uint32_t kSkipToState = 3;
constexpr uint32_t kShowState = 4;
constexpr uint32_t kLeavingState = 7;
constexpr uint32_t kWaitState = 9;
constexpr uint32_t kLeaveModeState = 10;

// The quit dialog's states and answers.
constexpr int32_t kDialogNone = 0;
constexpr int32_t kDialogAsked = 1;
constexpr int32_t kDialogLeaving = 2;
constexpr int32_t kAnswerYes = 0;
constexpr int32_t kAnswerNo = 1;
constexpr int32_t kAnswerBack = 2;

// The player backed out of the car list.
bool BackedOut(PanelScreen* screen) { return screen->cars.base.backed_out != 0; }

uint32_t CallSet(Guest& g, PanelScreen* screen, uint32_t slot) {
  return g.CallVirtual(At<PanelSet>(screen->base.car_list), slot);
}

uint32_t CallGroups(Guest& g, PanelScreen* screen, uint32_t slot) {
  return g.CallVirtual(At<GroupPair>(screen->base.groups), slot);
}

void DestroyPanelGroup(Guest& g, PanelGroup* group) {
  group->vtable = kPanelGroupVtable;
  DestructPanelGroupBase(g, reinterpret_cast<NodeBase*>(group));  // PanelGroupBase::~PanelGroupBase
}

// Type6PanelScreen::~Type6PanelScreen and Type7PanelScreen's.
void DestroyPanelScreen(Guest& g, PanelScreen* screen, uint32_t vtable) {
  screen->base.vtable = vtable;
  screen->groups.vtable = kGroupHolderVtable;
  DestructSinglePanelSet(g, &screen->cars);  // PanelSet::~PanelSet
  DestroyPanelGroup(g, &screen->group_b);
  DestroyPanelGroup(g, &screen->group_a);
  screen->base.vtable = kMachineScreenBaseVtable;
}

// The quit dialog on movie 16 (yes and no, yes picked).
void AskQuit(Guest& g, PanelScreen* screen, MessageDispatcher* messages, uint32_t message) {
  UiMovie* movie = FindMovie(kDialogMovie);
  SetSceneText(g, movie, -1, 0, kQuitTitle);
  SetSceneText(g, movie, 1, 3, kYesText);
  SetSceneText(g, movie, 1, 4, kNoText);
  movie->cursor = 1;
  QueueMessage(messages, message);
  screen->dialog = kDialogAsked;
  screen->answer = -1;
}

void DrawPanelScreen(Guest& g, PanelScreen* screen, MessageDispatcher* messages, uint32_t ask_quit) {
  PanelScreenDrawList(g, screen, messages);
  if (BackedOut(screen)) {
    AskQuit(g, screen, messages, ask_quit);
  }
}

// After a yes, waits for the fade out, then leaves the mode.
void Draw(Guest& g, PanelScreen* screen, MessageDispatcher* messages, uint32_t ask_quit) {
  if (screen->dialog == kDialogNone) {
    DrawPanelScreen(g, screen, messages, ask_quit);
    return;
  }
  const ScreenFades& fades = TheScreenFades();
  if (screen->dialog == kDialogLeaving && (fades.out_count[0] | fades.in_count[0]) == 0) {
    screen->base.machine.state = kLeaveModeState;
  }
}

Type67Car* CarOf(uint32_t address) { return At<Type67Car>(address); }

}  // namespace

void DestroyType6PanelScreen(Guest& g, PanelScreen* screen) {
  DestroyPanelScreen(g, screen, kType6PanelScreenVtable);
}

void DestroyType7PanelScreen(Guest& g, PanelScreen* screen) {
  DestroyPanelScreen(g, screen, kType7PanelScreenVtable);
}

UiMovie* PanelGroupMovie(PanelGroup* group) { return FindMovie(group->unknown_4); }

uint32_t PanelGroupRun(Guest& g, PanelGroup* group) {
  return UiMovieRun(g, PanelGroupMovie(group), 0u);
}

void PanelFadeIn(int32_t passes) {
  *At<u32_be>(kPanelFadePending) = 1;
  ScreenFadesFadeIn(passes, 0, 0, 0, 0);
}

void PanelFadeWait() {
  u32_be& pending = *At<u32_be>(kPanelFadePending);
  if (pending == 0) {
    return;
  }
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) == 0) {
    pending = 0;
  }
}

// The car list's input, then what it answered: a car picked, back, or the
// power graph asked.
void PanelScreenDrawList(Guest& g, PanelScreen* screen, MessageDispatcher* messages) {
  if (screen->base.car_list != 0) {
    CallSet(g, screen, PanelSetSlots::kHandleInput);
    uint32_t slot = 0;
    if (CallSet(g, screen, PanelSetSlots::kPicked) != 0) {
      slot = PanelScreenSlots::kPickCar;
    } else if (CallSet(g, screen, PanelSetSlots::kWentBack) != 0) {
      slot = PanelScreenSlots::kBack;
    } else if (CallSet(g, screen, PanelSetSlots::kWantsPowerGraph) != 0) {
      slot = PanelScreenSlots::kOpenPowerGraph;
    }
    if (slot != 0) {
      g.CallVirtual(screen, slot, messages);
    }
  }
  g.CallVirtual(screen, PanelScreenSlots::kAfterList, messages);
}

}  // namespace game

namespace {

using game::GroupPair;
using game::MessageDispatcher;
using game::PanelGroup;
using game::PanelScreen;
using game::PanelScreenSlots;
using game::PanelSetSlots;
using game::GroupPairSlots;
using guest::At;


}  // namespace

// GroupPair::WaitForFade
extern "C" GUEST_FUNC(sub_82247760) {
  SBX_TYPE67_FALLBACK(sub_82247760)
  game::PanelFadeWait();
}

// GroupPair::Run: the current group's movie.
extern "C" GUEST_FUNC(sub_82247798) {
  SBX_TYPE67_FALLBACK(sub_82247798)
  ctx.r3.u64 = game::PanelGroupRun(g, At<PanelGroup>(At<GroupPair>(ctx.r3.u32)->current));
}

// PanelFade::In
extern "C" GUEST_FUNC(sub_822477A0) {
  SBX_TYPE67_FALLBACK(sub_822477A0)
  game::PanelFadeIn(ctx.r3.s32);
}

// GroupPair::~GroupPair
void game::GroupPairDestroy(GroupPair* holder) { holder->vtable = kGroupHolderVtable; }

extern "C" GUEST_FUNC(sub_822477D8) {
  SBX_TYPE67_FALLBACK(sub_822477D8)
  game::GroupPairDestroy(At<GroupPair>(ctx.r3.u32));
}

// GroupPair::SelectA
extern "C" GUEST_FUNC(sub_822477E8) {
  SBX_TYPE67_FALLBACK(sub_822477E8)
  GroupPair* pair = At<GroupPair>(ctx.r3.u32);
  pair->current = pair->first;
}

// GroupPair::Reset: the first group current, its movie back to its pose.
extern "C" GUEST_FUNC(sub_822477F8) {
  SBX_TYPE67_FALLBACK(sub_822477F8)
  GroupPair* pair = At<GroupPair>(ctx.r3.u32);
  pair->current = pair->first;
  game::ResetPose(g, game::PanelGroupMovie(At<PanelGroup>(pair->first)));
}

// GroupPair::FinishAll
extern "C" GUEST_FUNC(sub_82247828) {
  SBX_TYPE67_FALLBACK(sub_82247828)
  GroupPair* pair = At<GroupPair>(ctx.r3.u32);
  game::UiMovieFinishAll(g, game::PanelGroupMovie(At<PanelGroup>(pair->first)));
  game::UiMovieFinishAll(g, game::PanelGroupMovie(At<PanelGroup>(pair->second)));
}

// SingleGroup::SingleGroup: its group at +4 (GroupPair's current).
void game::SingleGroupConstruct(GroupPair* holder, uint32_t group) {
  holder->current = group;
  holder->vtable = kSingleGroupVtable;
}

extern "C" GUEST_FUNC(sub_82247868) {
  SBX_TYPE67_FALLBACK(sub_82247868)
  game::SingleGroupConstruct(At<GroupPair>(ctx.r3.u32), ctx.r4.u32);
}

// SingleGroup::Reset
extern "C" GUEST_FUNC(sub_82247880) {
  SBX_TYPE67_FALLBACK(sub_82247880)
  game::ResetPose(g, game::PanelGroupMovie(At<PanelGroup>(At<GroupPair>(ctx.r3.u32)->current)));
}

// GroupPair::DeletingDestructor
extern "C" GUEST_FUNC(sub_82248728) {
  SBX_TYPE67_FALLBACK(sub_82248728)
  const uint32_t self = ctx.r3.u32;
  At<GroupPair>(self)->vtable = game::kGroupHolderVtable;
  if (ctx.r4.u32 & 1) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

// PanelGroup::Movie
extern "C" GUEST_FUNC(sub_82256940) {
  SBX_TYPE67_FALLBACK(sub_82256940)
  ctx.r3.u64 = guest::AddressOf(game::PanelGroupMovie(At<PanelGroup>(ctx.r3.u32)));
}

// PanelGroup::Run
extern "C" GUEST_FUNC(sub_82256980) {
  SBX_TYPE67_FALLBACK(sub_82256980)
  ctx.r3.u64 = game::PanelGroupRun(g, At<PanelGroup>(ctx.r3.u32));
}

// PanelGroup::~PanelGroup
extern "C" GUEST_FUNC(sub_8222F720) {
  SBX_TYPE67_FALLBACK(sub_8222F720)
  game::DestroyPanelGroup(g, At<PanelGroup>(ctx.r3.u32));
}

// MachineScreen::~MachineScreen
void game::MachineScreenDestroy(MachineScreen* screen) { screen->vtable = kMachineScreenBaseVtable; }

extern "C" GUEST_FUNC(sub_8224A568) {
  SBX_TYPE67_FALLBACK(sub_8224A568)
  game::MachineScreenDestroy(At<game::MachineScreen>(ctx.r3.u32));
}

// --- PanelScreen ---

// PanelScreen::OnBack, OnNo and OnYes: the quit dialog's answer.
extern "C" GUEST_FUNC(sub_8222E1E8) {
  SBX_TYPE67_FALLBACK(sub_8222E1E8)
  At<PanelScreen>(ctx.r3.u32)->answer = game::kAnswerBack;
}

extern "C" GUEST_FUNC(sub_8225E330) {
  SBX_TYPE67_FALLBACK(sub_8225E330)
  At<PanelScreen>(ctx.r3.u32)->answer = game::kAnswerNo;
}

extern "C" GUEST_FUNC(sub_8225E340) {
  SBX_TYPE67_FALLBACK(sub_8225E340)
  At<PanelScreen>(ctx.r3.u32)->answer = game::kAnswerYes;
}

// PanelScreen::IsLoaded: both group movies.
extern "C" GUEST_FUNC(sub_8222E230) {
  SBX_TYPE67_FALLBACK(sub_8222E230)
  const bool a = game::UiMoviesIsLoaded(game::kGroupMovieA);
  const bool b = game::UiMoviesIsLoaded(game::kGroupMovieB);
  ctx.r3.u64 = (a && b) ? 1 : 0;
}

// PanelScreen::OnDialogClosed: a yes fades out (then Draw leaves the mode).
extern "C" GUEST_FUNC(sub_8223DD48) {
  SBX_TYPE67_FALLBACK(sub_8223DD48)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  if (screen->answer != game::kAnswerYes) {
    screen->dialog = game::kDialogNone;
    return;
  }
  game::ScreenFadesFadeOut(15, 0, 0, 0, 0);  // 15: [0x82001BE8]
  screen->dialog = game::kDialogLeaving;
}

// PanelScreen::DeleteMovies
extern "C" GUEST_FUNC(sub_8223DDF8) {
  SBX_TYPE67_FALLBACK(sub_8223DDF8)
  game::UiMoviesDelete(g, game::kGroupMovieA);
  game::UiMoviesDelete(g, game::kGroupMovieB);
}

// PanelScreen::OpenEmpty and Open: shown at once when the movie's in, the car
// list opened on its rows (0) or its tabs (1); else the movie is opened first.
extern "C" GUEST_FUNC(sub_8223E070) {
  SBX_TYPE67_FALLBACK(sub_8223E070)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  if (screen->base.movie_loaded == 0) {
    screen->base.machine.state = game::kOpenState;
    return;
  }
  screen->base.machine.state = game::kShowState;
  g.CallVirtual(At<game::PanelSet>(screen->base.car_list), PanelSetSlots::kSetOpenKind, 0u);
}

extern "C" GUEST_FUNC(sub_82247988) {
  SBX_TYPE67_FALLBACK(sub_82247988)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  if (screen->base.movie_loaded == 0) {
    screen->base.machine.state = game::kOpenState;
    return;
  }
  screen->base.machine.state = game::kShowState;
  g.CallVirtual(At<game::PanelSet>(screen->base.car_list), PanelSetSlots::kSetOpenKind, 1u);
}

// PanelScreen::OnLeft
extern "C" GUEST_FUNC(sub_822466C0) {
  SBX_TYPE67_FALLBACK(sub_822466C0)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  game::CallSet(g, screen, PanelSetSlots::kOnLeft);
  game::CallGroups(g, screen, GroupPairSlots::kOnLeft);
}

// PanelScreen::DrawList
extern "C" GUEST_FUNC(sub_82246710) {
  SBX_TYPE67_FALLBACK(sub_82246710)
  game::PanelScreenDrawList(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// PanelScreen::Update: the fade, the car list, the current group's movie.
extern "C" GUEST_FUNC(sub_82246800) {
  SBX_TYPE67_FALLBACK(sub_82246800)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  if (screen->base.groups != 0) {
    game::CallGroups(g, screen, GroupPairSlots::kWaitForFade);
  }
  if (screen->base.car_list != 0) {
    game::CallSet(g, screen, PanelSetSlots::kUpdate);
  }
  if (screen->base.groups != 0) {
    game::CallGroups(g, screen, GroupPairSlots::kRun);
  }
}

// PanelScreen::OpenMovie
extern "C" GUEST_FUNC(sub_82246888) {
  SBX_TYPE67_FALLBACK(sub_82246888)
  g.CallVirtual(At<PanelScreen>(ctx.r3.u32), PanelScreenSlots::kOpenMovies);
}

// PanelScreen::Show: the car list told the car's tab, entry and color (unless
// it keeps its own), opened and built; the groups reset.
void game::PanelScreenShow(Guest& g, PanelScreen* screen) {
  if (screen->base.unknown_9652 == 0) {
    const std::pair<uint32_t, uint32_t> picks[] = {
        {PanelScreenSlots::kCarTab, PanelSetSlots::kSetPreviousTab},
        {PanelScreenSlots::kCarEntry, PanelSetSlots::kSetPreviousEntry},
        {PanelScreenSlots::kCarColor, PanelSetSlots::kSetPreviousColor},
    };
    for (const auto& [get, set] : picks) {
      const uint32_t value = g.CallVirtual(screen, get);
      g.CallVirtual(At<game::PanelSet>(screen->base.car_list), set, value);
    }
  }
  CallSet(g, screen, PanelSetSlots::kOpen);
  CallSet(g, screen, PanelSetSlots::kBuild);
  CallGroups(g, screen, GroupPairSlots::kReset);
}

extern "C" GUEST_FUNC(sub_82246898) {
  SBX_TYPE67_FALLBACK(sub_82246898)
  game::PanelScreenShow(g, At<PanelScreen>(ctx.r3.u32));
}

// PanelScreen::Suspend
extern "C" GUEST_FUNC(sub_82246998) {
  SBX_TYPE67_FALLBACK(sub_82246998)
  game::CallGroups(g, At<PanelScreen>(ctx.r3.u32), GroupPairSlots::kFinishAll);
}

// PanelScreen::OnMessage24
extern "C" GUEST_FUNC(sub_822469B0) {
  SBX_TYPE67_FALLBACK(sub_822469B0)
  g.CallVirtual(At<game::PanelSet>(At<PanelScreen>(ctx.r3.u32)->base.car_list), PanelSetSlots::kOnMessage24, 0u);
}

// PanelScreen::Init: the screen's set-up, then its machine.
void game::InitPanelScreen(Guest& g, PanelScreen* screen) {
  g.CallVirtual(screen, PanelScreenSlots::kSetUp);
  g.CallVirtual(screen, PanelScreenSlots::kInitMachine);
}

extern "C" GUEST_FUNC(sub_822469C8) {
  SBX_TYPE67_FALLBACK(sub_822469C8)
  game::InitPanelScreen(g, At<PanelScreen>(ctx.r3.u32));
}

// PanelScreen::OnEnter
extern "C" GUEST_FUNC(sub_822478A8) {
  SBX_TYPE67_FALLBACK(sub_822478A8)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  screen->base.movie_loaded = 0;
  game::CallSet(g, screen, PanelSetSlots::kReset);
  game::CallGroups(g, screen, GroupPairSlots::kSelectFirst);
  screen->base.machine.state = screen->base.opens_at_start != 0 ? game::kOpenState : game::kWaitState;
}

// PanelScreen::WaitForMovie
extern "C" GUEST_FUNC(sub_82247918) {
  SBX_TYPE67_FALLBACK(sub_82247918)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  const uint32_t loaded = g.CallVirtual(screen, PanelScreenSlots::kIsLoaded);
  screen->base.movie_loaded = loaded;
  if (loaded == 0) {
    return;
  }
  if (screen->base.unknown_9652 != 0) {
    screen->base.machine.state = game::kSkipToState;
  } else {
    screen->base.machine.state = screen->base.opens_at_start != 0 ? game::kWaitState : game::kShowState;
  }
}

// PanelScreen::Leave
extern "C" GUEST_FUNC(sub_822479C8) {
  SBX_TYPE67_FALLBACK(sub_822479C8)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  const uint32_t messages = ctx.r4.u32;
  game::CallSet(g, screen, PanelSetSlots::kFree);
  game::CallGroups(g, screen, GroupPairSlots::kFinishAll);
  g.CallVirtual(screen, PanelScreenSlots::kDeleteMovies, messages);
  screen->base.machine.state = game::kLeavingState;
}

// --- Type6PanelScreen and Type7PanelScreen ---

extern "C" GUEST_FUNC(sub_8222E180) {
  SBX_TYPE67_FALLBACK(sub_8222E180)
  game::DestroyPanelScreen(g, At<PanelScreen>(ctx.r3.u32), game::kType6PanelScreenVtable);
}

extern "C" GUEST_FUNC(sub_8223DCE0) {
  SBX_TYPE67_FALLBACK(sub_8223DCE0)
  game::DestroyPanelScreen(g, At<PanelScreen>(ctx.r3.u32), game::kType7PanelScreenVtable);
}

// Type6PanelScreen::DeletingDestructor
extern "C" GUEST_FUNC(sub_8222E5B8) {
  SBX_TYPE67_FALLBACK(sub_8222E5B8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::DestroyPanelScreen(g, At<PanelScreen>(ctx.r3.u32), game::kType6PanelScreenVtable);
  if (flags & 1) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

// The mode's car's tab, entry and color (the car list's picks before).
extern "C" GUEST_FUNC(sub_8222E270) {
  SBX_TYPE67_FALLBACK(sub_8222E270)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType6Car)->tab);
}

extern "C" GUEST_FUNC(sub_8222E280) {
  SBX_TYPE67_FALLBACK(sub_8222E280)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType6Car)->entry);
}

extern "C" GUEST_FUNC(sub_8222E290) {
  SBX_TYPE67_FALLBACK(sub_8222E290)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType6Car)->color);
}

extern "C" GUEST_FUNC(sub_8223DE28) {
  SBX_TYPE67_FALLBACK(sub_8223DE28)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType7Car)->tab);
}

extern "C" GUEST_FUNC(sub_8223DE38) {
  SBX_TYPE67_FALLBACK(sub_8223DE38)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType7Car)->entry);
}

extern "C" GUEST_FUNC(sub_8223DE48) {
  SBX_TYPE67_FALLBACK(sub_8223DE48)
  ctx.r3.u64 = uint32_t(game::CarOf(game::kType7Car)->color);
}

// Type7PanelScreen::OpenMovies
extern "C" GUEST_FUNC(sub_8223DDC0) {
  SBX_TYPE67_FALLBACK(sub_8223DDC0)
  game::UiMoviesOpen(g, game::kGroupMovieA, game::kType7GroupAssets[0]);
  ctx.r3.u64 = game::UiMoviesOpen(g, game::kGroupMovieB, game::kType7GroupAssets[1]) ? 1 : 0;
}

// Type6PanelScreen::AskQuit and Type7PanelScreen's.
extern "C" GUEST_FUNC(sub_8222E608) {
  SBX_TYPE67_FALLBACK(sub_8222E608)
  game::AskQuit(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType6Messages.ask_quit);
}

extern "C" GUEST_FUNC(sub_8223E0B0) {
  SBX_TYPE67_FALLBACK(sub_8223E0B0)
  game::AskQuit(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType7Messages.ask_quit);
}

// Type6PanelScreen::DrawList and Type7PanelScreen's.
extern "C" GUEST_FUNC(sub_8222E950) {
  SBX_TYPE67_FALLBACK(sub_8222E950)
  game::DrawPanelScreen(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType6Messages.ask_quit);
}

extern "C" GUEST_FUNC(sub_8223E4A0) {
  SBX_TYPE67_FALLBACK(sub_8223E4A0)
  game::DrawPanelScreen(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType7Messages.ask_quit);
}

// Type6PanelScreen::Draw and Type7PanelScreen's.
extern "C" GUEST_FUNC(sub_8222E9A0) {
  SBX_TYPE67_FALLBACK(sub_8222E9A0)
  game::Draw(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType6Messages.ask_quit);
}

extern "C" GUEST_FUNC(sub_8223E4F0) {
  SBX_TYPE67_FALLBACK(sub_8223E4F0)
  game::Draw(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType7Messages.ask_quit);
}

// Type6PanelScreen::Back and Type7PanelScreen's: back to the mode's menu.
extern "C" GUEST_FUNC(sub_8223CA48) {
  SBX_TYPE67_FALLBACK(sub_8223CA48)
  At<PanelScreen>(ctx.r3.u32)->base.machine.state = game::kWaitState;
  game::QueueMessage(At<MessageDispatcher>(ctx.r4.u32), game::kType6Messages.back);
}

extern "C" GUEST_FUNC(sub_8223E3F8) {
  SBX_TYPE67_FALLBACK(sub_8223E3F8)
  At<PanelScreen>(ctx.r3.u32)->base.machine.state = game::kWaitState;
  game::QueueMessage(At<MessageDispatcher>(ctx.r4.u32), game::kType7Messages.back);
}

// Type6PanelScreen::OpenPowerGraph and Type7PanelScreen's.
extern "C" GUEST_FUNC(sub_82244BF8) {
  SBX_TYPE67_FALLBACK(sub_82244BF8)
  game::QueueMessage(At<MessageDispatcher>(ctx.r4.u32), game::kType6Messages.power_graph);
}

extern "C" GUEST_FUNC(sub_8223E450) {
  SBX_TYPE67_FALLBACK(sub_8223E450)
  game::QueueMessage(At<MessageDispatcher>(ctx.r4.u32), game::kType7Messages.power_graph);
}

// ---- PickCar: the picked car made the mode's car.

namespace {

using game::MessageDispatcher;
using game::PanelScreen;
using guest::Guest;

// What a car list's slot 18 answers: its pick (the entry is the page's first
// plus the row, the color likewise) and the tab's entries.
struct CarListPick {
  static constexpr uint32_t kSlot = 18;

  uint8_t unknown_0[28];
  guest::i32_be tab;
  guest::i32_be first;
  guest::i32_be row;
  guest::i32_be first_color;
  guest::i32_be color_row;
  uint8_t unknown_48[1568];
  guest::u32_be entries;  // The tab's car dealer entries (their car id at +8432).
};
GUEST_OFFSET(CarListPick, tab, 28);
GUEST_OFFSET(CarListPick, entries, 1616);

constexpr int32_t kGarageTab = 2;
constexpr uint32_t kPickedState = 9;
constexpr uint32_t kEntryCarId = 8432;
constexpr uint16_t kNoColor = 0xFFFF;

CarListPick* Pick(Guest& g, PanelScreen* screen) {
  return At<CarListPick>(g.CallVirtual(At<guest::u32_be>(screen->base.car_list), CarListPick::kSlot));
}

// The picked entry: each read asks the list twice, as the original does.
int32_t PickedEntry(Guest& g, PanelScreen* screen) {
  const CarListPick* row = Pick(g, screen);
  const CarListPick* first = Pick(g, screen);
  return int32_t(uint32_t(first->first) + uint32_t(row->row));
}

// Type6PanelScreen::PickCar and Type7PanelScreen's: the mode's car reset and
// made from the pick (the garage's car copied, else the entry's model with
// the pick's color, the old one kept as the previous); its tab, entry and
// color stored, the screen waiting, back to the menu.
void PickCar(Guest& g, PanelScreen* screen, game::MessageDispatcher* messages, uint32_t car_address,
             uint32_t back) {
  game::Type67Car* car = At<game::Type67Car>(car_address);
  game::Car* made = At<game::Car>(car_address);
  game::GarageCarReset(g, reinterpret_cast<game::GarageCar*>(car));  // GarageCar::Reset
  if (Pick(g, screen)->tab == kGarageTab) {
    game::SaveData* save = game::SaveDataOf(0);
    const int32_t entry = PickedEntry(g, screen);
    renderer::Memcpy(g, guest::AddressOf(car),
                     guest::AddressOf(&save->garage.CarAt(uint32_t(entry))),
                     uint32_t(sizeof(game::SavedCar)));  // memcpy
  } else {
    const int32_t entry = PickedEntry(g, screen);
    const uint32_t entries = Pick(g, screen)->entries;
    const uint32_t model = *At<guest::u32_be>(*guest::Element<guest::u32_be>(entries, uint32_t(entry)) + kEntryCarId);
    game::CarSetModelAndClass(g, At<game::SavedCar>(guest::AddressOf(car)), model);
    const CarListPick* row = Pick(g, screen);
    const CarListPick* first = Pick(g, screen);
    const int16_t color = int16_t(uint32_t(first->first_color) + uint32_t(row->color_row));
    if (uint16_t(made->unknown_4) == kNoColor) {
      made->unknown_4 = color;
    }
    made->unknown_2 = made->unknown_0;
    made->unknown_0 = uint16_t(color);
  }
  car->tab = Pick(g, screen)->tab;
  const int32_t entry = PickedEntry(g, screen);
  car->color = int16_t(uint16_t(made->unknown_0));
  car->entry = entry;
  screen->base.machine.state = kPickedState;
  game::QueueMessage(messages, back);
}

}  // namespace

extern "C" GUEST_FUNC(sub_8222E6E8) {
  SBX_TYPE67_FALLBACK(sub_8222E6E8)
  PickCar(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType6Car,
          game::kType6Messages.back);
}

extern "C" GUEST_FUNC(sub_8223E190) {
  SBX_TYPE67_FALLBACK(sub_8223E190)
  PickCar(g, At<PanelScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType7Car,
          game::kType7Messages.back);
}
