// Race flow (--native_race_flow): the race mode's state machine handlers and
// its transition table.

#include "base/settings.h"
#include "game/input.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/vehicle.h"

SBX_SETTING_BOOL(native_race_flow, true, "Overrides", "Race", "Race flow handlers.");

namespace game::race_flow {

using guest::At;
using guest::Guest;

namespace {


// Handlers, native in racer_controllers.cpp and here.
constexpr uint32_t kOnEnd = 0x8215D538;      // RaceFlow::OnEnd
constexpr uint32_t kOnSetUp = 0x8215D678;    // RaceFlow::OnSetUp
constexpr uint32_t kOnAbort = 0x8215D700;    // RaceFlow::OnAbort
constexpr uint32_t kOnHold = 0x8215DAE0;     // RaceFlow::OnHold
constexpr uint32_t kOnState16 = 0x8215DAE8;  // RaceFlow::OnState16
constexpr uint32_t kOnState14 = 0x8215DB80;  // RaceFlow::OnState14
constexpr uint32_t kOnState34 = 0x8215DB88;  // RaceFlow::OnState34
constexpr uint32_t kOnState7 = 0x8215E808;   // RaceFlow::OnState7
constexpr uint32_t kOnState22 = 0x8215E810;  // RaceFlow::OnState22
constexpr uint32_t kOnState23 = 0x8215E8A8;  // RaceFlow::OnState23

constexpr Transition kTransitions[] = {
    {RaceState::kStart, RaceMessage::kTick, kOnSetUp, RaceState::kWaiting},
    {RaceState::kWaiting, RaceMessage::kCountdownStart, Transition::kNoHandler, RaceState::kCountdown},
    {RaceState::kWaiting, RaceMessage::kFreeStart, Transition::kNoHandler, RaceState::kFreeStart},
    {RaceState::kWaiting, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kWaiting, RaceMessage::kDemoStart, Transition::kNoHandler, RaceState::kDemo},
    {RaceState::kDemo, RaceMessage::kTick, kOnState34, RaceState::kStay},
    {RaceState::kDemo, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kFreeStart, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kFreeStart, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kFreeStart, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kFreeRun, RaceMessage::kTick, kOnState7, RaceState::kStay},
    {RaceState::kFreeRun, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kPaused},
    {RaceState::kFreeRun, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kFreeRun, RaceMessage::kFreeRunEvent, Transition::kNoHandler, RaceState::kQuitFree},
    {RaceState::kFreeRun, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kFreeRun, RaceMessage::kCalledOff, Transition::kNoHandler, RaceState::kCalledOff},
    {RaceState::kPaused, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kRollingLoad, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kRollingLoad, RaceMessage::kStandingStart, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kStageLoad, RaceMessage::kTick, kOnState16, RaceState::kStay},
    {RaceState::kStageLoad, RaceMessage::kCountdownStart, Transition::kNoHandler, RaceState::kCountdown},
    {RaceState::kStageLoad, RaceMessage::kCalledOff, Transition::kNoHandler, RaceState::kCalledOff},
    {RaceState::kStageLoad, RaceMessage::kRollingLoad, Transition::kNoHandler, RaceState::kRollingLoad},
    {RaceState::kQuitFree, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kQuitFree, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kReplayLoad, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kReplayLoad, RaceMessage::kCountdownStart, Transition::kNoHandler, RaceState::kCountdown},
    {RaceState::kCountdown, RaceMessage::kTick, kOnState22, RaceState::kStay},
    {RaceState::kCountdown, RaceMessage::kCountdownDone, Transition::kNoHandler, RaceState::kRace},
    {RaceState::kCountdown, RaceMessage::kCalledOff, Transition::kNoHandler, RaceState::kCalledOff},
    {RaceState::kCalledOff, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kCalledOff, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kRace, RaceMessage::kTick, kOnState23, RaceState::kStay},
    {RaceState::kRace, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kRacePaused},
    {RaceState::kRace, RaceMessage::kRaceOver, Transition::kNoHandler, RaceState::kAfterRaceMenu},
    {RaceState::kRace, RaceMessage::kAfterReplay, Transition::kNoHandler, RaceState::kAfterRaceMenu},
    {RaceState::kRace, RaceMessage::kNextStageSet, Transition::kNoHandler, RaceState::kRollingReload},
    {RaceState::kRace, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kRace, RaceMessage::kMessage58, Transition::kNoHandler, RaceState::kRacePaused},
    {RaceState::kRacePaused, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kRace},
    {RaceState::kRacePaused, RaceMessage::kMessage58, Transition::kNoHandler, RaceState::kRace},
    {RaceState::kRacePaused, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kRollingReload, RaceMessage::kTick, kOnState14, RaceState::kStay},
    {RaceState::kRollingReload, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kAfterRaceMenu, RaceMessage::kTick, kOnHold, RaceState::kStay},
    {RaceState::kAfterRaceMenu, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kStageLoad},
    {RaceState::kAfterRaceMenu, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kAfterRaceMenu, RaceMessage::kReplayAgain, Transition::kNoHandler, RaceState::kReplayLoad},
    {RaceState::kAfterRaceMenu, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kAfterRaceMenu, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kAborting, RaceMessage::kTick, kOnAbort, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kDone, kOnEnd, RaceState::kUnloaded},
};

}  // namespace

// RaceFlow::Init
void Init(RaceFlow* flow) {
  flow->machine.state = RaceState::kStart;
  flow->step = 0;
  if (At<RaceData>(*At<u32_be>(kRaceDataPointer))->play_mode == game::RaceData::kPlaySystemLink) {
    flow->first_player = 0;
    flow->second_player = 0;
  } else {
    flow->first_player = 0;
    flow->second_player = 1;
  }
  AddTransitions(&flow->machine, guest::AddressOf(flow), kTransitions);
}

// CarInputs::ClearAll
void ClearCarInputs(Guest& g) {
  for (int car = 0; car < Vehicles::kCount; car++) {
    g.Call(sub_820C9488, uint32_t(*guest::Element<u32_be>(kCarInputs, uint32_t(car))));  // CarInput::Clear
  }
}

// RaceFlow::OnAbort
void OnAbort(Guest& g, RaceFlow* flow) {
  ClearCarInputs(g);
  flow->machine.state = RaceState::kWaiting;
}

// RaceFlow::AiUnlessFlagged
void DriveRacersByAi(Guest& g) {
  for (int32_t i = 0; i < game::RaceRacerCount(); i++) {
    const RaceRacers* manager = At<RaceRacers>(*At<u32_be>(kRaceRacers));
    const uint32_t vehicle = manager->racers[i]->vehicle;
    // The original's Vehicle::Get call here is unused and has no effect.
    const uint32_t flags = manager->racers[i]->flags;
    const bool held = (flags & RacerFlags::kInStage) == 0 || (flags & RacerFlags::kOut) != 0;
    game::RacerDriveByAi(g, vehicle, held ? 1u : 0u);
  }
}

}  // namespace game::race_flow

#define SBX_RACE_FLOW_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!SBX_GET(native_race_flow)) {  \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  guest::Guest g(ctx, base);

// CarInputs::ClearAll
extern "C" REX_FUNC(sub_82102438) {
  SBX_RACE_FLOW_FALLBACK(sub_82102438)
  game::race_flow::ClearCarInputs(g);
}

// RaceFlow::OnAbort: r3 the race flow.
extern "C" REX_FUNC(sub_8215D700) {
  SBX_RACE_FLOW_FALLBACK(sub_8215D700)
  game::race_flow::OnAbort(g, guest::At<game::RaceFlow>(ctx.r3.u32));
}

// RaceFlow::AiUnlessFlagged, and OnState14 which jumps to it. Returns 1.
extern "C" REX_FUNC(sub_8215DA58) {
  SBX_RACE_FLOW_FALLBACK(sub_8215DA58)
  game::race_flow::DriveRacersByAi(g);
  ctx.r3.u64 = 1;
}
extern "C" REX_FUNC(sub_8215DB80) {
  SBX_RACE_FLOW_FALLBACK(sub_8215DB80)
  game::race_flow::DriveRacersByAi(g);
  ctx.r3.u64 = 1;
}

// RaceFlow::Init: r3 the flow.
extern "C" REX_FUNC(sub_8215E9A8) {
  SBX_RACE_FLOW_FALLBACK(sub_8215E9A8)
  game::race_flow::Init(guest::At<game::RaceFlow>(ctx.r3.u32));
}
