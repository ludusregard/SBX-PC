// The game modes: the message state machines, the
// modes' and race mode members' constructors and destructors, the race
// overlays' machine, Modes::Tick and GameMessages::Dispatch.
//
// StateTable::Handle keeps title_screen.cpp's override (autosave and the
// boot mode log), which calls ours in place of the recompiled function.

#include "game/memory.h"
#include "game/sound_layer.h"
#include "game/game_modes.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/model.h"
#include "game/race_camera.h"
#include "game/race_overlays.h"
#include "game/race_scene.h"
#include "game/race_sounds.h"
#include "game/race_states.h"
#include "game/race_world.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/system_events.h"
#include "game/type67_screens.h"
#include "game/type8_mode.h"
#include "game/xapi.h"
#include "hooks/custom_music.h"
#include "game/race_hud_machine.h"
#include "game/type8_mode.h"
#include "hooks/title_screen.h"
#include "subtick/input.h"


namespace {
using game::Buffer28Reset;

// Writable; Member13360 copies it to +452 (31 in the game file).
constexpr uint32_t kSetting452 = 0x82608B14;

using game::Buffer28;
using game::GameObject;
using game::Handler;
using game::RaceModeMember;
using game::RaceOverlaysMachine;
using game::StateEntry;
using game::StateKey;
using game::StateTable;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kEmptyHandlerVtable = 0x82006954;
// StateTable::Find's default handler, made once.
constexpr uint32_t kDefaultHandler = 0x826B5848;
constexpr uint32_t kDefaultHandlerMade = 0x826B5868;  // Bit 0.

// Modes::Modes's globals.
constexpr uint32_t kModesVtable = 0x82006A88;
constexpr uint32_t kModesOwner = 0x825F3264;  // Twice.
constexpr uint32_t kModesWord = 0x826B586C;
constexpr uint32_t kModesWord2 = 0x826AA81C;
constexpr uint32_t kModesWords = 0x826AA820;  // Seven words.
constexpr uint32_t kModesWord3 = 0x826AA850;
constexpr uint32_t kModesWord4 = 0x826B5870;

constexpr uint32_t kModeVtable = 0x82006990;
constexpr uint32_t kModeMemberVtable = 0x82006AB8;
constexpr uint32_t kModeMember2Vtable = 0x82006984;
constexpr uint32_t kRaceModeMemberVtable = 0x82006AF8;
constexpr uint32_t kObject1104Vtable = 0x82006ACC;
constexpr uint32_t kObject1104Vtable2 = 0x82006AC4;
constexpr uint32_t kObject384Vtable = 0x82006ABC;
constexpr uint32_t kMember13360Vtable = 0x820092F0;
constexpr uint32_t kMember56896Vtable = 0x82006AD4;
constexpr uint32_t kMember67760Vtable = 0x820092F8;
constexpr uint32_t kBuffer28Vtable = 0x820092D0;


// --- The state machines ---

int32_t IndexOf(StateTable* machine, const StateKey& key) {
  for (uint32_t i = 0; i < machine->count; i++) {
    if (machine->entries[i].key == key) {
      return int32_t(i);
    }
  }
  return -1;
}

// Points the target at its own copy of the object.
void SetHandler(Handler& to, const Handler& from) {
  for (int i = 0; i < 6; i++) {
    to.object[i] = from.object[i];
  }
  to.target = AddressOf(to.object);
  to.next_state = from.next_state;
}

}  // namespace

namespace {

// StateTable::Add
void Add(StateTable* machine, const StateKey& key, const Handler& handler) {
  if (machine->count > StateTable::kEntries) {
    // Only an overwritten table gets here; the search below runs off it.
    SBX_LOG_ERROR("game modes: the state table at {:08X} holds {} entries", AddressOf(machine),
                  uint32_t(machine->count));
  }
  const int32_t index = IndexOf(machine, key);
  if (index != -1) {
    SetHandler(machine->entries[index].handler, handler);
    return;
  }
  // Both are read before the entry's written (the game builds it on its
  // stack, then copies it in), so they may point into the table.
  const StateKey new_key = key;
  Handler new_handler;
  SetHandler(new_handler, handler);
  StateEntry& entry = machine->entries[machine->count];
  machine->count += 1;
  entry.key = new_key;
  SetHandler(entry.handler, new_handler);
}

// StateTable::Find: the default handler is made on the first call.
Handler* Find(StateTable* machine, const StateKey& key) {
  u32_be* made = At<u32_be>(kDefaultHandlerMade);
  Handler* fallback = At<Handler>(kDefaultHandler);
  if ((*made & 1) == 0) {
    *made |= 1;
    fallback->object[0] = kEmptyHandlerVtable;
    fallback->target = AddressOf(fallback->object);
    fallback->next_state = 0;
  }
  const int32_t index = IndexOf(machine, key);
  return index == -1 ? fallback : &machine->entries[index].handler;
}

using game::ConstructStateTable;

// --- The race mode's members ---

void ConstructObject(GameObject* object, uint32_t vtable) {
  object->car = 0;
  object->viewport = 0;
  object->target.SetW(1.0f);
  object->vtable = vtable;
}

void ConstructObject1104(game::GameObject1104* object, uint32_t vtable) {
  ConstructObject(&object->object, vtable);
  object->unknown_1088.w = 1.0f;
}

void ConstructObject384(game::GameObject384* object) {
  ConstructObject(&object->object, kObject384Vtable);
  object->unknown_352.w = 1.0f;
}

// Buffer28::Free
void FreeBuffer(Guest& g, Buffer28* buffer) {
  constexpr uint32_t kMemRelease = 0x8000;
  if (buffer->block != 0) {
    game::memory::FreeVirtual(g, buffer->block, 0u, kMemRelease);  // VirtualFree
    buffer->block = 0;
  }
}


void ConstructMember13360(Guest& g, game::Member13360* member) {
  ConstructObject(&member->object, kMember13360Vtable);
  member->view.eye.w = 1.0f;
  member->view.target.w = 1.0f;
  member->view.up.w = 1.0f;
  for (Buffer28& buffer : member->buffers) {
    buffer.vtable = kBuffer28Vtable;
    buffer.unknown_12 = -1;
    buffer.unknown_16 = -1;
    buffer.block = 0;
    buffer.unknown_24 = 0;
  }
  ConstructObject384(&member->unknown_43136);
  member->zone = -1;
  member->unknown_448 = 0;
  member->zone_count = *At<u32_be>(kSetting452);
  for (Buffer28& buffer : member->buffers) {
    Buffer28Reset(g, &buffer);
  }
}

// Member13360::~Member13360: the buffers, last first.
void DestroyMember13360(Guest& g, game::Member13360* member) {
  for (int i = 3; i >= 0; i--) {
    Buffer28* buffer = &member->buffers[i];  // Buffer28::~Buffer28
    buffer->vtable = kBuffer28Vtable;
    FreeBuffer(g, buffer);
  }
}

// XPRHolder::XPRHolder
void ConstructXPRHolder(game::XPRHolder* holder) {
  holder->xpr = game::XPR{};
  holder->textures[0] = {};
  holder->textures[1] = {};
}

void ConstructMember56896(game::Member56896* member) {
  ConstructObject(&member->object, kMember56896Vtable);
  ConstructXPRHolder(&member->logo.texture);
}

void ConstructMember67760(game::Member67760* member) {
  ConstructObject(&member->object, kMember67760Vtable);
  member->list.Reset();
  member->unknown_748 = 0;
  member->unknown_752 = 0;
  member->unknown_756 = 2;
}

void ConstructRaceModeMember(Guest& g, RaceModeMember* member) {
  ConstructStateTable(&member->machine);
  member->machine.count = 0;
  member->machine.state = 0;
  member->vtable = kRaceModeMemberVtable;
  ConstructObject1104(&member->hood_cameras[0], kObject1104Vtable);
  ConstructObject1104(&member->hood_cameras[1], kObject1104Vtable);
  ConstructObject1104(&member->cockpit_camera.camera, kObject1104Vtable2);
  ConstructObject384(&member->chase_camera);
  ConstructMember13360(g, &member->tv_cameras);
  ConstructMember56896(&member->scripted_camera);
  ConstructMember67760(&member->unknown_camera);
  for (game::Block1104& block : member->unknown_68528) {
    block.unknown_1072.w = 1.0f;
  }
  member->unknown_77360 = -1;
  member->unknown_77364 = 0;
  member->unknown_77368 = 0;
  member->unknown_77372 = 0;
}

template <typename Fn>
void EachOverlay(RaceOverlaysMachine* machine, Fn fn) {
  for (auto& overlay : machine->overlays) {
    if (overlay != nullptr) {
      fn(overlay.get());
    }
  }
}

// --- The modes ---

using game::MessageDispatcher;
using game::Mode;
using game::Modes;
using game::RaceMode;

// The modes' vtables (+0 and +32).
constexpr uint32_t kRaceModeVtable = 0x82006CCC;
constexpr uint32_t kRaceModeVtable2 = 0x82006CC0;
constexpr uint32_t kMode6Vtable = 0x82010700;
constexpr uint32_t kMode6Vtable2 = 0x820106F4;
constexpr uint32_t kMode7Vtable = 0x82010C64;
constexpr uint32_t kMode7Vtable2 = 0x82010C58;
constexpr uint32_t kMode8Vtable = 0x82006CF8;
constexpr uint32_t kMode8Vtable2 = 0x82006CEC;
constexpr uint32_t kBootModeVtable = 0x82006B08;
constexpr uint32_t kBootModeVtable2 = 0x82006AFC;
constexpr uint32_t kGarageModeVtable = 0x82006B34;
constexpr uint32_t kGarageModeVtable2 = 0x82006B28;
constexpr uint32_t kTitleModeVtable = 0x82006B78;
constexpr uint32_t kTitleModeVtable2 = 0x82006B6C;
constexpr uint32_t kParkingModeVtable = 0x82006BBC;
constexpr uint32_t kParkingModeVtable2 = 0x82006BB0;
constexpr uint32_t kMode9Vtable = 0x82006C44;
constexpr uint32_t kMode9Vtable2 = 0x82006C38;
constexpr uint32_t kMode10Vtable = 0x82006C88;
constexpr uint32_t kMode10Vtable2 = 0x82006C7C;
constexpr uint32_t kMode12Vtable = 0x82006C04;
constexpr uint32_t kMode12Vtable2 = 0x82006BF8;

constexpr uint32_t kNextModeThunk = 0x8214F480;  // Mode::NextModeThunk

void ConstructMode(Mode* mode) {
  mode->member_vtable = kModeMemberVtable;
  mode->member = AddressOf(&mode->member_vtable);
  mode->member2_vtable = kModeMember2Vtable;
  mode->vtable = kModeVtable;
}

GUEST_SIZE(MessageDispatcher, 812);

void ClearDispatcher(MessageDispatcher* dispatcher) {
  dispatcher->handler_count = 0;
  for (game::Message& message : dispatcher->queue) {
    message.id = 0;
    message.arguments[0] = 0;
    message.arguments[1] = 0;
  }
  dispatcher->queued = 0;
  dispatcher->read = 0;
}

// The first steps of every mode's constructor.
void ConstructModeBase(Mode* mode) {
  ConstructMode(mode);
  ClearDispatcher(mode->dispatcher());
}

void SetVtables(Mode* mode, uint32_t vtable, uint32_t vtable2) {
  mode->vtable = vtable;
  mode->member2_vtable = vtable2;
}

void ConstructEmptyMachine(StateTable* machine) {
  ConstructStateTable(machine);
  machine->count = 0;
  machine->state = 0;
}

using game::memory::DeleteIfFlagged;

void ConstructRaceMode(Guest& g, RaceMode* race) {
  ConstructModeBase(&race->mode);
  SetVtables(&race->mode, kRaceModeVtable, kRaceModeVtable2);
  ConstructEmptyMachine(&race->course_setup);
  ConstructRaceModeMember(g, &race->member);
  ConstructEmptyMachine(&race->scene_machine.machine);
  ConstructEmptyMachine(&race->race_flow.machine);
  ConstructEmptyMachine(&race->states.machine);
  ConstructEmptyMachine(&race->world.machine);
  ConstructEmptyMachine(&race->machine_128648);
  ConstructEmptyMachine(&race->machine_138268);
  game::XprConstruct(&race->xpr);  // XPR::XPR
  ConstructEmptyMachine(&race->overlays.machine);
  for (auto& overlay : race->overlays.overlays) {  // RaceOverlays::Clear
    overlay = nullptr;
  }
  ConstructEmptyMachine(&race->machine_157636);
}

void DestroyRaceModeMember(Guest& g, RaceModeMember* member) {
  member->vtable = kRaceModeMemberVtable;
  game::XPRHolder* holder = &member->scripted_camera.logo.texture;  // XPRHolder::~XPRHolder
  holder->textures[0] = {};
  holder->textures[1] = {};
  game::XprFree(g, &holder->xpr);  // XPR::~XPR
  DestroyMember13360(g, &member->tv_cameras);
}

void DestroyRaceMode(Guest& g, RaceMode* race) {
  SetVtables(&race->mode, kRaceModeVtable, kRaceModeVtable2);
  game::RaceOverlaysDestroy(g, race->overlays.overlays);  // RaceOverlays::Destroy
  DestroyRaceModeMember(g, &race->member);
  SetVtables(&race->mode, kModeVtable, kModeMember2Vtable);
}

// --- The race overlays' machine ---

// The overlays machine's own state numbering.
struct OverlayState {
  static constexpr uint32_t kStay = 0;
  static constexpr uint32_t kStart = 0;
  static constexpr uint32_t kMade = 1;
  static constexpr uint32_t kSetUp = 2;
  static constexpr uint32_t kWaiting = 3;
  static constexpr uint32_t kRunning = 5;
  static constexpr uint32_t kPaused = 6;
  static constexpr uint32_t kAborted = 7;
  static constexpr uint32_t kLeft = 8;
};

// Its handlers, called on the machine.
constexpr uint32_t kSetFlags = 0x8215BCB8;        // RaceOverlaysMachine::SetFlags
constexpr uint32_t kSetFlag820 = 0x8215BCF0;      // RaceOverlaysMachine::SetFlag820
constexpr uint32_t kResetOverlays = 0x8215BD30;   // RaceOverlaysMachine::ResetOverlays
constexpr uint32_t kClearFlags = 0x8215BDA0;      // RaceOverlaysMachine::ClearFlags
constexpr uint32_t kRunOverlays = 0x8215C0A0;     // RaceOverlays::Run on the overlays
constexpr uint32_t kRecordOverlays = 0x8215C0A8;  // RaceOverlays::Record on the overlays
constexpr uint32_t kMakeOverlays = 0x8215C5D0;    // sub_8215C158 on the overlays
constexpr uint32_t kFreeOverlays = 0x8215C5D8;    // sub_8215C0B0 and sub_8215BEE0 on the overlays
constexpr uint32_t kSetUpOverlays = 0x8215C610;   // sub_8215C230 on the overlays
constexpr uint32_t kRestart = 0x8216AA30;         // State back to 1

using game::RaceMessage;
using game::Transition;

constexpr Transition kOverlayTransitions[] = {
    {OverlayState::kStart, RaceMessage::kTick, kMakeOverlays, OverlayState::kMade},
    {OverlayState::kMade, RaceMessage::kCourseReady, Transition::kDoNothing, OverlayState::kWaiting},
    {OverlayState::kWaiting, RaceMessage::kCourseDrawn, kSetUpOverlays, OverlayState::kSetUp},
    {OverlayState::kSetUp, RaceMessage::kFreeStart, Transition::kNoHandler, OverlayState::kRunning},
    {OverlayState::kSetUp, RaceMessage::kDemoStart, Transition::kNoHandler, OverlayState::kRunning},
    {OverlayState::kSetUp, RaceMessage::kStageLoad, kSetFlags, OverlayState::kRunning},
    {OverlayState::kSetUp, RaceMessage::kReplayAgain, kResetOverlays, OverlayState::kPaused},
    {OverlayState::kRunning, RaceMessage::kTick, kRunOverlays, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kStageLoad, kSetFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kNextStage, kSetFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kNextStageSet, kSetFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kRollingReloaded, kSetFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kStageEnd, kSetFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kCalledOff, kClearFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kRaceOver, kClearFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kCountdownStart, kSetFlag820, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kCountdownDone, kSetFlag820, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kReplayAgain, kResetOverlays, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kReplayStart, kResetOverlays, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kMessage47, kResetOverlays, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kAfterReplay, kClearFlags, OverlayState::kStay},
    {OverlayState::kRunning, RaceMessage::kLeftPause, Transition::kNoHandler, OverlayState::kPaused},
    {OverlayState::kRunning, RaceMessage::kLoaded, Transition::kNoHandler, OverlayState::kPaused},
    {OverlayState::kRunning, RaceMessage::kMessage58, Transition::kNoHandler, OverlayState::kPaused},
    {OverlayState::kPaused, RaceMessage::kTick, kRecordOverlays, OverlayState::kStay},
    {OverlayState::kPaused, RaceMessage::kLeftPause, Transition::kNoHandler, OverlayState::kRunning},
    {OverlayState::kPaused, RaceMessage::kLoaded, Transition::kNoHandler, OverlayState::kRunning},
    {OverlayState::kPaused, RaceMessage::kMessage58, Transition::kNoHandler, OverlayState::kRunning},
    {OverlayState::kPaused, RaceMessage::kAbort, Transition::kNoHandler, OverlayState::kAborted},
    {OverlayState::kRunning, RaceMessage::kAbort, Transition::kNoHandler, OverlayState::kAborted},
    {OverlayState::kAborted, RaceMessage::kTick, kRestart, OverlayState::kStay},
    {OverlayState::kPaused, RaceMessage::kLeaveRace, kFreeOverlays, OverlayState::kLeft},
    {OverlayState::kRunning, RaceMessage::kLeaveRace, kFreeOverlays, OverlayState::kLeft},
};

}  // namespace

// RaceOverlaysMachine::Init
void game::InitRaceOverlaysMachine(Guest& g, RaceOverlaysMachine* machine) {
  static constexpr FunctorSlots kSlots[] = {
      {452, 1380}, {644, 932}, {196, 1636}, {2020, 836}, {2148, 1444}, {516, 1060}, {260, 1764},
      {772, 1124}, {324, 1508}, {580, 1188}, {388, 1700}, {708, 1252}, {100, 1572}, {132, 1316},
      {164, 1828}, {228, 868}, {292, 900}, {356, 964}, {420, 1028}, {484, 1092}, {548, 1156},
      {1924, 1220}, {1988, 1284}, {2052, 1348}, {612, 1412}, {2116, 1476}, {2180, 1540},
      {1956, 1604}, {2084, 1668}, {1892, 1732}, {676, 1796}, {740, 1860}, {804, 996}};
  machine->machine.state = OverlayState::kStart;
  AddTransitionsOnFrame(g, &machine->machine, AddressOf(machine), kOverlayTransitions, kSlots, 2272);
}

namespace {

// RaceMode::Init (slot 0)
void InitRaceMode(Guest& g, RaceMode* race) {
  guest::StackFrame frame(g.ctx, 176);  // The original's, so the Inits' frames sit where theirs did.
  if (race->member.machine.count != 0) {
    // Only an overwritten race gets here (RaceMode::RaceMode clears it).
    SBX_LOG_ERROR("game modes: the race at {:08X} has {} camera states before its Init",
                  AddressOf(race), uint32_t(race->member.machine.count));
  }
  race->initialized = 1;
  game::CourseSetupInit(g, &race->course_setup);
  game::race_flow::Init(g, &race->race_flow);
  game::RaceWorldInit(g, &race->world);
  game::camera_modes::InitDirectorStates(g, &race->member);
  game::race_states::Init(g, &race->states);
  game::race_scene::InitMachine(g, &race->scene_machine);
  RaceHudMachineInit(g, reinterpret_cast<game::RaceHudMachine*>(&race->machine_128648));
  game::RaceSoundsInit(g, At<game::RaceSounds>(AddressOf(&race->machine_138268)));
  game::InitRaceOverlaysMachine(g, &race->overlays);
  MessageDispatcher* dispatcher = race->mode.dispatcher();
  game::AddMessageHandler(dispatcher, &race->course_setup);
  game::AddMessageHandler(dispatcher, &race->race_flow.machine);
  game::AddMessageHandler(dispatcher, &race->world.machine);
  game::AddMessageHandler(dispatcher, &race->member.machine);
  game::AddMessageHandler(dispatcher, &race->states.machine);
  game::AddMessageHandler(dispatcher, &race->scene_machine.machine);
  game::AddMessageHandler(dispatcher, &race->machine_128648);
  game::AddMessageHandler(dispatcher, &race->machine_138268);
  game::AddMessageHandler(dispatcher, &race->overlays.machine);
  game::LoadingScreenShow(g, 1, 0, -1);
  game::SetNextModeDelegate(&race->mode);
}

void ConstructMode852(game::Mode852* mode, uint32_t vtable, uint32_t vtable2, bool clear_word) {
  ConstructModeBase(&mode->mode);
  if (clear_word) {
    mode->unknown_848 = 0;
  }
  SetVtables(&mode->mode, vtable, vtable2);
}

// The boot mode (type 3): its machine starts empty.
void ConstructBootMode(game::BootMode* mode) {
  ConstructModeBase(&mode->mode);
  SetVtables(&mode->mode, kBootModeVtable, kBootModeVtable2);
  ConstructEmptyMachine(&mode->machine.machine);
}

void ConstructModeType8Member(Guest& g, game::ModeType8Member* member) {
  Type8Screen0Construct(g, At<game::Type8Screen0>(guest::AddressOf(member)));
  game::ConstructScreenMachine(g, &member->screen_9792);
  game::Type8ListScreenConstruct(g,
                                 guest::At<game::Type8ListScreen>(guest::AddressOf(member->unknown_19544)));
  game::Type8ColorListScreenConstruct(g,
                                      guest::At<game::Type8ColorListScreen>(guest::AddressOf(member->unknown_30912)));
  game::Type8PanelScreenConstruct(g,
                                  guest::At<game::Type8PanelScreen>(guest::AddressOf(member->unknown_42740)));
  game::ConstructScreenMachine(g, &member->screen_57992);
  game::ConstructScreenMachine(g, &member->screen_67632);
  game::ConstructScreenMachine(g, &member->screen_77272);
  member->unknown_86916 = 0;
  member->unknown_86912 = 0;
}

void DestroyModeType8Member(Guest& g, game::ModeType8Member* member) {
  game::Type8PanelScreenDestroy(g,
                                guest::At<game::Type8PanelScreen>(guest::AddressOf(member->unknown_42740)));
  DestroyColorListPart(g, reinterpret_cast<game::Type8ColorListPart*>(member->unknown_41952));
  game::ColorListScreenDestroy(g,
                               guest::At<game::ColorListScreen>(guest::AddressOf(member->unknown_30912)));
  DestroyListPart(g, reinterpret_cast<game::Type8ListPart*>(member->unknown_30388));
  game::Type8ListBaseDestroy(g,
                             guest::At<game::Type8ListBase>(guest::AddressOf(member->unknown_19544)));
  Type8Screen0Destruct(g, At<game::Type8Screen0>(guest::AddressOf(member)));
}

void ConstructModeType8(Guest& g, game::ModeType8* mode) {
  ConstructModeBase(&mode->mode);
  SetVtables(&mode->mode, kMode8Vtable, kMode8Vtable2);
  ConstructModeType8Member(g, &mode->member);
}

void DestroyModeType8(Guest& g, game::ModeType8* mode) {
  SetVtables(&mode->mode, kMode8Vtable, kMode8Vtable2);
  DestroyModeType8Member(g, &mode->member);
  SetVtables(&mode->mode, kModeVtable, kModeMember2Vtable);
}

// Mode::Create: 0 for type 11, out of range, or no memory.
uint32_t CreateMode(Guest& g, uint32_t type) {
  // The 852-byte modes: their vtables (+0, +32).
  struct Kind {
    uint32_t bytes;
    uint32_t vtable;
    uint32_t vtable2;
  };
  static constexpr uint32_t kSmall = sizeof(game::Mode852);
  const Kind kinds[12] = {
      {sizeof(RaceMode), 0, 0},                                // 1 the race
      {kSmall, kGarageModeVtable, kGarageModeVtable2},         // 2 the garage
      {sizeof(game::BootMode), 0, 0},                          // 3 the boot
      {kSmall, kTitleModeVtable, kTitleModeVtable2},           // 4 the title
      {kSmall, kParkingModeVtable, kParkingModeVtable2},       // 5 the parking area
      {kSmall, kMode6Vtable, kMode6Vtable2},                   // 6
      {kSmall, kMode7Vtable, kMode7Vtable2},                   // 7
      {sizeof(game::ModeType8), 0, 0},                         // 8 (never made)
      {kSmall, kMode9Vtable, kMode9Vtable2},                   // 9
      {kSmall, kMode10Vtable, kMode10Vtable2},                 // 10
      {0, 0, 0},                                               // 11: none
      {kSmall, kMode12Vtable, kMode12Vtable2},                 // 12
  };
  if (type - 1 > 11 || type == 11) {
    return 0;
  }
  const Kind& kind = kinds[type - 1];
  const uint32_t mode = game::memory::OperatorNew(g, kind.bytes);  // operator new
  if (mode == 0) {
    return 0;
  }
  switch (type) {
    case 1:
      ConstructRaceMode(g, At<RaceMode>(mode));
      break;
    case 3:
      ConstructBootMode(At<game::BootMode>(mode));
      break;
    case 6:
      // Only type 6 clears its word +848.
      ConstructMode852(At<game::Mode852>(mode), kind.vtable, kind.vtable2, true);
      break;
    case 2:
    case 4:
    case 5:
    case 7:
    case 9:
    case 10:
    case 12:
      ConstructMode852(At<game::Mode852>(mode), kind.vtable, kind.vtable2, false);
      break;
    default:
      ConstructModeType8(g, At<game::ModeType8>(mode));
      break;
  }
  return mode;
}

// GameMessages::Dispatch
void DispatchMessages(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 144);
  game::Message* message = At<game::Message>(frame.Local(80));
  while (dispatcher->queued != 0) {
    dispatcher->queued -= 1;
    const uint32_t index = dispatcher->read;
    dispatcher->read = index + 1;
    *message = dispatcher->queue[index % MessageDispatcher::kQueue];
    for (uint32_t i = 0; i < dispatcher->handler_count; i++) {
      // StateTable::Handle (wrapped: title_screen.cpp)
      Handler* handler =
          At<Handler>(hooks::StateTableHandle(g, uint32_t(dispatcher->handlers[i]),
                                              guest::AddressOf(message)));
      g.CallVirtual(At<void>(handler->target), 0, dispatcher);
    }
  }
}

// Modes::Tick's globals.
constexpr uint32_t kPlayFrames = 0x826B5870;
constexpr uint32_t kModeType = 0x825F3264;      // The mode running.
constexpr uint32_t kPreviousModeType = 0x825F3268;
constexpr uint32_t kLayerAnswers = 0x826B5840;  // Two words the layer's slot 1 answers.
constexpr uint32_t kMenuMusicLoaded = 0x826B5874;
constexpr uint32_t kInFrontEnd = 0x826B5878;
constexpr uint32_t kActionMappers = 0x826AA85C;
constexpr uint32_t kFrameCountdown = 0x825F180C;
constexpr uint32_t kSounds = 0x826B5960;        // [it] an object, its slot 5.
constexpr uint32_t kBankNames = 0x820069B0;     // Bgm::Load's.

// Return addresses other hooks tell these calls apart by (custom_music.cpp,
// subtick/input.cpp).
constexpr uint32_t kMenuMusicLoadReturn = 0x82107B38;
constexpr uint32_t kMapperUpdateReturn = 0x82107B4C;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// The menu music plays in these.
bool IsFrontEndMode(int32_t type) {
  switch (type) {
    case 2: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 12:
      return true;
    default:
      return false;
  }
}

// Modes::Tick
void TickModes(Guest& g, Modes* modes, uint32_t layer) {
  constexpr uint32_t kLayerAnswerSlot = 1;
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t memory_status = frame.Local(112);  // GlobalMemoryStatus's, never read
  Global(kPlayFrames) += 1;

  if (modes->mode == nullptr) {
    game::xapi::MemoryStatusOf(g, At<game::MemoryStatus>(memory_status));  // GlobalMemoryStatus
    modes->mode = At<Mode>(CreateMode(g, Global(kModeType)));
    game::ModesSetChecks(g, int32_t(Global(kModeType)));
    game::SetSceneTargetMode(uint32_t(Global(kModeType)));
    game::SetPresenceForMode(g, uint32_t(Global(kModeType)));
    g.CallVirtual(modes->mode.get(), Mode::kSetUpSlot);
    At<u32_be>(kLayerAnswers)[0] = g.CallVirtual(At<void>(layer), kLayerAnswerSlot);
    At<u32_be>(kLayerAnswers)[1] = g.CallVirtual(At<void>(layer), kLayerAnswerSlot);
  }

  if (int32_t(Global(kMenuMusicLoaded)) == 0 && int32_t(Global(kInFrontEnd)) == 1) {
    uint8_t* flag = At<uint8_t>(frame.Local(80));
    u32_be* bank = At<u32_be>(frame.Local(88));
    *flag = 0;
    *bank = 1;
    custom_music::LoadBgm(g, AddressOf(bank), kBankNames, AddressOf(flag),
                          kMenuMusicLoadReturn);  // Bgm::Load
    Global(kMenuMusicLoaded) = 1;
  }

  {
    guest::ReturnAddress from(g, kMapperUpdateReturn);
    subtick::UpdateActionMappers(g, uint32_t(Global(kActionMappers)));  // ActionMappers::Update
  }
  Global(kFrameCountdown) -= 1;
  game::system_events::NetworkUpdate(g);  // Network::Update (the mode type unused)
  game::SignInWatchUpdate(g, modes->mode.address);
  game::FlipBillboardRing();

  game::NextMode* answer = At<game::NextMode>(frame.Local(104));
  game::NextMode* next = At<game::NextMode>(frame.Local(88));
  const uint32_t delegate = modes->mode->member;  // Its slot 0: ModeDelegate::Invoke
  g.CallAddress(*At<u32_be>(*At<u32_be>(delegate)), answer, delegate);
  *next = *answer;
  game::ScreenFadesUpdate(g);
  if (next->change != 0) {
    Global(kPreviousModeType) = Global(kModeType);
    Global(kModeType) = next->mode;
    g.CallVirtual(modes->mode.get(), Mode::kEndSlot);
    if (modes->mode != nullptr) {
      g.CallVirtual(modes->mode.get(), Mode::kDeleteSlot, 1u);
    }
    modes->mode = nullptr;
    game::SignInWatchOnModeChange(g);
    game::ActionMappersSetBlocked(0);
    game::xapi::MemoryStatusOf(g, At<game::MemoryStatus>(memory_status));
  }

  const bool front_end = IsFrontEndMode(int32_t(Global(kModeType)));
  const int32_t loaded = int32_t(Global(kMenuMusicLoaded));
  Global(kInFrontEnd) = front_end ? 1 : 0;
  if (loaded == 1 && !front_end) {
    constexpr uint32_t kUnloadSlot = 5;
    u32_be* bank = At<u32_be>(frame.Local(96));
    *bank = 1;
    g.CallVirtual(At<void>(Global(kSounds)), kUnloadSlot, bank);
    Global(kMenuMusicLoaded) = 0;
  }
}

}  // namespace

void game::QueueMessage(MessageDispatcher* dispatcher, uint32_t message) {
  dispatcher->queued += 1;
  Message& slot = dispatcher->queue[(dispatcher->read + dispatcher->queued - 1) %
                                    MessageDispatcher::kQueue];
  slot.id = message;
  slot.arguments[0] = 0;
  slot.arguments[1] = 0;
}

void game::ConstructScriptedCamera(game::Member56896* camera) { ConstructMember56896(camera); }

void game::AddState(StateTable* machine, const StateKey& key, const Handler& handler) {
  Add(machine, key, handler);
}

void game::AddTransitionsOnFrame(guest::Guest& g, StateTable* machine, uint32_t owner,
                                 const Transition* transitions, const FunctorSlots* slots,
                                 size_t count, uint32_t frame_bytes, uint32_t vtable) {
  constexpr uint32_t kKey = 80;
  constexpr size_t kFunctorWords = 6;
  guest::StackFrame frame(g.ctx, frame_bytes);  // Size 0 (kCallerFrame): the caller's.
  for (size_t i = 0; i < count; i++) {
    const Transition& transition = transitions[i];
    const uint32_t built = frame.Local(slots[i].built);
    const uint32_t copy = frame.Local(slots[i].copy);
    *At<u32_be>(built - 4) = built;  // The functor's address (unread).
    u32_be* functor = At<u32_be>(built);
    if (transition.function == Transition::kNoHandler) {
      functor[0] = HandlerVtables::kEmpty;
    } else {
      functor[0] = vtable;
      functor[1] = owner;
      functor[2] = transition.function;
      if (vtable == HandlerVtables::kAdjusted) {
        functor[3] = 0;
      }
    }
    u32_be* copied = At<u32_be>(copy);
    for (size_t w = 0; w < kFunctorWords; w++) {
      copied[w] = uint32_t(functor[w]);
    }
    *At<u32_be>(copy - 4) = copy;
    copied[kFunctorWords] = transition.next_state;
    StateKey* key = At<StateKey>(frame.Local(kKey));
    key->words[0] = transition.state;
    key->words[1] = transition.message;
    key->words[2] = 0;
    key->words[3] = 0;
    AddState(machine, *key, *At<Handler>(copy - 4));
  }
}

void game::AddMessageHandler(MessageDispatcher* dispatcher, StateTable* machine) {
  const uint32_t index = dispatcher->handler_count;
  dispatcher->handler_count = index + 1;
  dispatcher->handlers[index] = AddressOf(machine);
}

// As the boot and race modes' set-ups set it.
void game::SetNextModeDelegate(Mode* mode) {
  mode->delegate_object = AddressOf(mode);
  mode->delegate_function = kNextModeThunk;
  mode->delegate_adjustment = 0;
  mode->member_vtable = game::ModeDelegate::kVtable;
  mode->member = AddressOf(&mode->member_vtable);
}

// Modes::Modes
void game::ConstructModes(Modes* modes, uint32_t owner) {
  modes->vtable = kModesVtable;
  At<u32_be>(kModesOwner)[0] = owner;
  At<u32_be>(kModesOwner)[1] = owner;
  modes->mode = nullptr;
  *At<u32_be>(kModesWord) = 0;
  *At<u32_be>(kModesWord2) = 0;
  for (int i = 0; i < 7; i++) {
    At<u32_be>(kModesWords)[i] = 0;
  }
  *At<u32_be>(kModesWord3) = 0;
  *At<u32_be>(kModesWord4) = 0;
}

#define SBX_GAME_MODES_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

namespace game {

void Buffer28Reset(Guest& g, Buffer28* buffer) {
  FreeBuffer(g, buffer);
  buffer->unknown_12 = -1;
  buffer->unknown_16 = -1;
  buffer->block = 0;
  buffer->unknown_24 = 0;
}

}  // namespace game

// Modes::Modes: r4 the owner.
extern "C" GUEST_FUNC(sub_82106980) {
  SBX_GAME_MODES_FALLBACK(sub_82106980)
  game::ConstructModes(At<game::Modes>(ctx.r3.u32), ctx.r4.u32);
}

// StateKey::Equals
extern "C" GUEST_FUNC(sub_821061D0) {
  SBX_GAME_MODES_FALLBACK(sub_821061D0)
  ctx.r3.u64 = *At<StateKey>(ctx.r3.u32) == *At<StateKey>(ctx.r4.u32);
}

// StateTable::IndexOf
extern "C" GUEST_FUNC(sub_82106230) {
  SBX_GAME_MODES_FALLBACK(sub_82106230)
  ctx.r3.s64 = IndexOf(At<StateTable>(ctx.r3.u32), *At<StateKey>(ctx.r4.u32));
}

// StateTable::Add: r4 the key, r5 the handler.
extern "C" GUEST_FUNC(sub_821062E8) {
  SBX_GAME_MODES_FALLBACK(sub_821062E8)
  Add(At<StateTable>(ctx.r3.u32), *At<StateKey>(ctx.r4.u32), *At<Handler>(ctx.r5.u32));
}

// StateTable::Find: r4 the key.
extern "C" GUEST_FUNC(sub_82106380) {
  SBX_GAME_MODES_FALLBACK(sub_82106380)
  ctx.r3.u64 = AddressOf(Find(At<StateTable>(ctx.r3.u32), *At<StateKey>(ctx.r4.u32)));
}

// StateTable::StateTable
extern "C" GUEST_FUNC(sub_82107230) {
  SBX_GAME_MODES_FALLBACK(sub_82107230)
  ConstructStateTable(At<StateTable>(ctx.r3.u32));
}

// Mode::Mode
extern "C" GUEST_FUNC(sub_82106D98) {
  SBX_GAME_MODES_FALLBACK(sub_82106D98)
  ConstructMode(At<game::Mode>(ctx.r3.u32));
}

// RaceOverlaysMachine::Init
extern "C" GUEST_FUNC(sub_8215C618) {
  SBX_GAME_MODES_FALLBACK(sub_8215C618)
  game::InitRaceOverlaysMachine(g, At<RaceOverlaysMachine>(ctx.r3.u32));
}

// RaceOverlaysMachine's flag setters.
extern "C" GUEST_FUNC(sub_8215BCB8) {  // RaceOverlaysMachine::SetFlags
  SBX_GAME_MODES_FALLBACK(sub_8215BCB8)
  EachOverlay(At<RaceOverlaysMachine>(ctx.r3.u32), [](game::CarOverlays* overlay) {
    overlay->unknown_772 = 1;
    overlay->unknown_776 = 1;
  });
}

extern "C" GUEST_FUNC(sub_8215BDA0) {  // RaceOverlaysMachine::ClearFlags
  SBX_GAME_MODES_FALLBACK(sub_8215BDA0)
  EachOverlay(At<RaceOverlaysMachine>(ctx.r3.u32), [](game::CarOverlays* overlay) {
    overlay->unknown_772 = 0;
    overlay->unknown_776 = 0;
    overlay->unknown_780 = 0;
  });
}

extern "C" GUEST_FUNC(sub_8215BCF0) {  // RaceOverlaysMachine::SetFlag820
  SBX_GAME_MODES_FALLBACK(sub_8215BCF0)
  EachOverlay(At<RaceOverlaysMachine>(ctx.r3.u32), [](game::CarOverlays* overlay) {
    overlay->unknown_772 = 1;
    overlay->unknown_776 = 0;
  });
}

// RaceOverlaysMachine::ResetOverlays: slot 3 is the overlay's Reset.
extern "C" GUEST_FUNC(sub_8215BD30) {
  SBX_GAME_MODES_FALLBACK(sub_8215BD30)
  EachOverlay(At<RaceOverlaysMachine>(ctx.r3.u32), [&](game::CarOverlays* overlay) {
    g.CallVirtual(overlay, 3);
    overlay->unknown_780 = 1;
  });
}

// StateTable::Handle (sub_82106410). Called from title_screen.cpp's wrapper.
Handler* game::StateTableHandleMessage(StateTable* machine, const Message* message) {
  StateKey key;
  key.words[1] = message->id;
  key.words[2] = message->arguments[0];
  key.words[3] = message->arguments[1];
  key.words[0] = machine->state;
  Handler* handler = Find(machine, key);
  if (handler->next_state != 0) {
    machine->state = handler->next_state;
  }
  return handler;
}

// GameMessages::Dispatch (sub_82106478): called from subtick's wrapper
// (game_messages.cpp) when it doesn't run its own.
void game::GameMessagesDispatch(Guest& g, MessageDispatcher* dispatcher) {
  DispatchMessages(g, dispatcher);
}

// Modes::Tick (sub_82107A38, state slot 10). Called from subtick's wrapper
// (per_frame_logic.cpp).
void game::ModesTick(Guest& g, Modes* modes, uint32_t layer) { TickModes(g, modes, layer); }

// XPRHolder::XPRHolder
extern "C" GUEST_FUNC(sub_82106928) {
  SBX_GAME_MODES_FALLBACK(sub_82106928)
  ConstructXPRHolder(At<game::XPRHolder>(ctx.r3.u32));
}

// Member13360::~Member13360
extern "C" GUEST_FUNC(sub_82106B78) {
  SBX_GAME_MODES_FALLBACK(sub_82106B78)
  DestroyMember13360(g, At<game::Member13360>(ctx.r3.u32));
}

// Member56896::Member56896
extern "C" GUEST_FUNC(sub_82106BC8) {
  SBX_GAME_MODES_FALLBACK(sub_82106BC8)
  game::Member56896* member = At<game::Member56896>(ctx.r3.u32);
  ConstructMember56896(member);
  ctx.r3.u64 = AddressOf(member);
}

// RaceModeMember::~RaceModeMember
extern "C" GUEST_FUNC(sub_82106C68) {
  SBX_GAME_MODES_FALLBACK(sub_82106C68)
  DestroyRaceModeMember(g, At<RaceModeMember>(ctx.r3.u32));
}

// RaceModeMember::RaceModeMember
extern "C" GUEST_FUNC(sub_82107290) {
  SBX_GAME_MODES_FALLBACK(sub_82107290)
  RaceModeMember* member = At<RaceModeMember>(ctx.r3.u32);
  ConstructRaceModeMember(g, member);
  ctx.r3.u64 = AddressOf(member);
}

// BootMode::BootMode
extern "C" GUEST_FUNC(sub_82106DF8) {
  SBX_GAME_MODES_FALLBACK(sub_82106DF8)
  ConstructBootMode(At<game::BootMode>(ctx.r3.u32));
}

// The 852-byte modes' constructors: the garage (2), title (4), parking area (5), 12, 9
// and 10.
#define SBX_MODE852_CONSTRUCTOR(address, vtable, vtable2)                      \
  extern "C" GUEST_FUNC(sub_##address) {                                       \
    SBX_GAME_MODES_FALLBACK(sub_##address)                                     \
    ConstructMode852(At<game::Mode852>(ctx.r3.u32), vtable, vtable2, false);   \
  }
SBX_MODE852_CONSTRUCTOR(82106F30, kGarageModeVtable, kGarageModeVtable2)
SBX_MODE852_CONSTRUCTOR(82106FB0, kTitleModeVtable, kTitleModeVtable2)
SBX_MODE852_CONSTRUCTOR(82107030, kParkingModeVtable, kParkingModeVtable2)
SBX_MODE852_CONSTRUCTOR(821070B0, kMode12Vtable, kMode12Vtable2)
SBX_MODE852_CONSTRUCTOR(82107130, kMode9Vtable, kMode9Vtable2)
SBX_MODE852_CONSTRUCTOR(821071B0, kMode10Vtable, kMode10Vtable2)
#undef SBX_MODE852_CONSTRUCTOR

// MachineMember::MachineMember
extern "C" GUEST_FUNC(sub_82108280) {
  SBX_GAME_MODES_FALLBACK(sub_82108280)
  StateTable* machine = At<StateTable>(ctx.r3.u32);
  ConstructStateTable(machine);
  machine->count = 0;
  machine->state = 0;
  ctx.r3.u64 = AddressOf(machine);
}

// Buffer28::~Buffer28 and Buffer28::Reset
extern "C" GUEST_FUNC(sub_82150C90) {
  SBX_GAME_MODES_FALLBACK(sub_82150C90)
  Buffer28* buffer = At<Buffer28>(ctx.r3.u32);
  buffer->vtable = kBuffer28Vtable;
  FreeBuffer(g, buffer);
}

extern "C" GUEST_FUNC(sub_82150CA0) {
  SBX_GAME_MODES_FALLBACK(sub_82150CA0)
  Buffer28Reset(g, At<Buffer28>(ctx.r3.u32));
}

// Member13360::Member13360
extern "C" GUEST_FUNC(sub_82153110) {
  SBX_GAME_MODES_FALLBACK(sub_82153110)
  game::Member13360* member = At<game::Member13360>(ctx.r3.u32);
  ConstructMember13360(g, member);
  ctx.r3.u64 = AddressOf(member);
}

// Member67760::Member67760
extern "C" GUEST_FUNC(sub_82153D78) {
  SBX_GAME_MODES_FALLBACK(sub_82153D78)
  ConstructMember67760(At<game::Member67760>(ctx.r3.u32));
}

// Transition::Assign: r4 the source.
extern "C" GUEST_FUNC(sub_82106170) {
  SBX_GAME_MODES_FALLBACK(sub_82106170)
  StateEntry* to = At<StateEntry>(ctx.r3.u32);
  const StateEntry* from = At<StateEntry>(ctx.r4.u32);
  to->key = from->key;
  SetHandler(to->handler, from->handler);
}

// Transition::Make: r4 the key, r5 the handler.
extern "C" GUEST_FUNC(sub_82106290) {
  SBX_GAME_MODES_FALLBACK(sub_82106290)
  StateEntry* to = At<StateEntry>(ctx.r3.u32);
  to->key = *At<StateKey>(ctx.r4.u32);
  SetHandler(to->handler, *At<Handler>(ctx.r5.u32));
}

// Mode::Create: r4 the type.
extern "C" GUEST_FUNC(sub_821078D0) {
  SBX_GAME_MODES_FALLBACK(sub_821078D0)
  ctx.r3.u64 = CreateMode(g, ctx.r4.u32);
}

// The modes' constructors.
extern "C" GUEST_FUNC(sub_821074E0) {  // RaceMode::RaceMode
  SBX_GAME_MODES_FALLBACK(sub_821074E0)
  RaceMode* race = At<RaceMode>(ctx.r3.u32);
  ConstructRaceMode(g, race);
  ctx.r3.u64 = AddressOf(race);
}

extern "C" GUEST_FUNC(sub_822342E8) {  // ModeType6::ModeType6
  SBX_GAME_MODES_FALLBACK(sub_822342E8)
  game::Mode852* mode = At<game::Mode852>(ctx.r3.u32);
  ConstructMode852(mode, kMode6Vtable, kMode6Vtable2, true);
  ctx.r3.u64 = AddressOf(mode);
}

extern "C" GUEST_FUNC(sub_82243E90) {  // ModeType7::ModeType7
  SBX_GAME_MODES_FALLBACK(sub_82243E90)
  game::Mode852* mode = At<game::Mode852>(ctx.r3.u32);
  ConstructMode852(mode, kMode7Vtable, kMode7Vtable2, false);
  ctx.r3.u64 = AddressOf(mode);
}

extern "C" GUEST_FUNC(sub_82107798) {  // ModeType8::ModeType8
  SBX_GAME_MODES_FALLBACK(sub_82107798)
  game::ModeType8* mode = At<game::ModeType8>(ctx.r3.u32);
  ConstructModeType8(g, mode);
  ctx.r3.u64 = AddressOf(mode);
}

extern "C" GUEST_FUNC(sub_82107708) {  // ModeType8Member::ModeType8Member
  SBX_GAME_MODES_FALLBACK(sub_82107708)
  game::ModeType8Member* member = At<game::ModeType8Member>(ctx.r3.u32);
  ConstructModeType8Member(g, member);
  ctx.r3.u64 = AddressOf(member);
}

// The destructors.
extern "C" GUEST_FUNC(sub_82107640) {  // RaceMode::~RaceMode
  SBX_GAME_MODES_FALLBACK(sub_82107640)
  DestroyRaceMode(g, At<RaceMode>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82107820) {  // ModeType8::~ModeType8
  SBX_GAME_MODES_FALLBACK(sub_82107820)
  DestroyModeType8(g, At<game::ModeType8>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82106D28) {  // ModeType8Member::~ModeType8Member
  SBX_GAME_MODES_FALLBACK(sub_82106D28)
  DestroyModeType8Member(g, At<game::ModeType8Member>(ctx.r3.u32));
}

// The deleting destructors: r4 bit 0 to free.
extern "C" GUEST_FUNC(sub_821076B8) {  // RaceMode
  SBX_GAME_MODES_FALLBACK(sub_821076B8)
  const uint32_t race = ctx.r3.u32, flags = ctx.r4.u32;
  DestroyRaceMode(g, At<RaceMode>(race));
  ctx.r3.u64 = DeleteIfFlagged(g, race, flags);
}

extern "C" GUEST_FUNC(sub_82106CD8) {  // RaceModeMember
  SBX_GAME_MODES_FALLBACK(sub_82106CD8)
  const uint32_t member = ctx.r3.u32, flags = ctx.r4.u32;
  DestroyRaceModeMember(g, At<RaceModeMember>(member));
  ctx.r3.u64 = DeleteIfFlagged(g, member, flags);
}

extern "C" GUEST_FUNC(sub_82107880) {  // ModeType8
  SBX_GAME_MODES_FALLBACK(sub_82107880)
  const uint32_t mode = ctx.r3.u32, flags = ctx.r4.u32;
  DestroyModeType8(g, At<game::ModeType8>(mode));
  ctx.r3.u64 = DeleteIfFlagged(g, mode, flags);
}

extern "C" GUEST_FUNC(sub_82243F28) {  // Mode (the base and the 852-byte modes)
  SBX_GAME_MODES_FALLBACK(sub_82243F28)
  const uint32_t mode = ctx.r3.u32, flags = ctx.r4.u32;
  SetVtables(At<Mode>(mode), kModeVtable, kModeMember2Vtable);
  ctx.r3.u64 = DeleteIfFlagged(g, mode, flags);
}

// Mode::NoNextMode
extern "C" GUEST_FUNC(sub_8222D748) {
  SBX_GAME_MODES_FALLBACK(sub_8222D748)
  game::NextMode* answer = At<game::NextMode>(ctx.r3.u32);
  answer->mode = 0;
  answer->change = 0;
}

// RaceMode::Init (slot 0)
extern "C" GUEST_FUNC(sub_821503B0) {
  SBX_GAME_MODES_FALLBACK(sub_821503B0)
  InitRaceMode(g, At<RaceMode>(ctx.r3.u32));
}

// Buffer28::Free: leaves r3 as the original does (0 with no block, else
// VirtualFree's answer).
void game::Buffer28Free(Guest& g, Buffer28* buffer) { FreeBuffer(g, buffer); }

extern "C" GUEST_FUNC(sub_821506B8) {
  SBX_GAME_MODES_FALLBACK(sub_821506B8)
  Buffer28* buffer = At<Buffer28>(ctx.r3.u32);
  ctx.r3.u64 = buffer->block;
  game::Buffer28Free(g, buffer);
}

// BootMode::~BootMode (its machine's destructor is empty) and its deleting
// destructor.
namespace {
void DestroyBootMode(Mode* mode) {
  SetVtables(mode, kBootModeVtable, kBootModeVtable2);
  SetVtables(mode, kModeVtable, kModeMember2Vtable);
}
}  // namespace

extern "C" GUEST_FUNC(sub_82106E80) {
  SBX_GAME_MODES_FALLBACK(sub_82106E80)
  DestroyBootMode(At<Mode>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82106EE0) {
  SBX_GAME_MODES_FALLBACK(sub_82106EE0)
  const uint32_t mode = ctx.r3.u32;
  DestroyBootMode(At<Mode>(mode));
  if ((ctx.r4.u32 & 1) != 0) {
    game::memory::OperatorDelete(g, mode);  // operator delete
  }
  ctx.r3.u64 = mode;
}

// StateTable::Restart (a transition's handler): back to state 1.
extern "C" GUEST_FUNC(sub_8216AA30) {
  SBX_GAME_MODES_FALLBACK(sub_8216AA30)
  At<game::StateTable>(ctx.r3.u32)->state = 1;
}

// --- Bgm::Load (wrapped: src/hooks/custom_music.cpp) ---

namespace {

// Bgm::Load (sub_82106540): a music bank's sound and wave banks loaded
// through the sound manager by its name: bgm_tmp_01 to bgm_tmp_17 and
// BGM_SYSTEM are the archive's 22970 + i and 22988 + i; any other name
// gets SB_SYSTEM_SE's (22885, 22886). The two ids are handed over by
// address, from the original's frame.
uint32_t BgmLoad(Guest& g, uint32_t kind, uint32_t name, uint32_t flag) {
  constexpr uint32_t kSoundManager = 0x826B5960;  // Holds the sound manager.
  // The names in the order the game tries them (.rdata strings).
  static constexpr uint32_t kNames[] = {
      0x82006A70, 0x82006A64, 0x82006A58, 0x82006A4C, 0x82006A40, 0x82006A34,
      0x82006A28, 0x82006A1C, 0x82006A10, 0x82006A7C, 0x82006A04, 0x820069F8,
      0x820069EC, 0x820069E0, 0x820069D4, 0x820069C8, 0x820069BC, 0x820069B0,
  };
  constexpr uint32_t kFirstSoundBank = 22970;
  constexpr uint32_t kFirstWaveBank = 22988;
  constexpr uint32_t kSystemSoundBank = 22885;  // SB_SYSTEM_SE
  constexpr uint32_t kSystemWaveBank = 22886;
  guest::StackFrame frame(g.ctx, 288);
  int found = -1;
  for (int i = 0; i < int(std::size(kNames)); i++) {
    if (game::LstrcmpA(g, name, kNames[i]) == 0) {  // lstrcmpA
      found = i;
      break;
    }
  }
  uint32_t sound_at;
  uint32_t wave_at;
  if (found >= 0) {
    sound_at = frame.Local(84);
    wave_at = frame.Local(80);
    *At<u32_be>(sound_at) = kFirstSoundBank + uint32_t(found);
    *At<u32_be>(wave_at) = kFirstWaveBank + uint32_t(found);
  } else {
    sound_at = frame.Local(80);
    wave_at = frame.Local(84);
    *At<u32_be>(sound_at) = kSystemSoundBank;
    *At<u32_be>(wave_at) = kSystemWaveBank;
  }
  return g.CallVirtual(At<void>(*At<u32_be>(kSoundManager)), game::AudioManagerSlots::kLoadBanks, kind, name, flag, wave_at,
                       sound_at);
}

}  // namespace

// Bgm::Load: the music's kind word, the bank's name and a flag word, all
// passed on. Called from custom music's wrapper, which may swap the name.
uint32_t game::BgmLoadBanks(Guest& g, uint32_t kind, uint32_t name, uint32_t flag) {
  return BgmLoad(g, kind, name, flag);
}
