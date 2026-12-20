// The game modes, their message state machines and the race mode's members.

#pragma once

#include "game/camera_modes.h"
#include "game/fixed_list.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/track_zones.h"
#include "game/ui_movie_nodes.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// A state machine's key: the state, then the message's three words.
struct StateKey {
  u32_be words[4];

  bool operator==(const StateKey& other) const {
    for (int i = 0; i < 4; i++) {
      if (words[i] != other.words[i]) {
        return false;
      }
    }
    return true;
  }
};

// A functor kept inside the entry, and the state to go to (0 to stay).
struct Handler {
  u32_be target;     // The functor's object: `object` here.
  u32_be object[6];  // Its first word is its vtable.
  u32_be next_state;
};
GUEST_SIZE(Handler, 32);

struct StateEntry {
  StateKey key;
  Handler handler;
};
GUEST_SIZE(StateEntry, 48);

struct StateTable {
  static constexpr uint32_t kEntries = 200;

  StateEntry entries[kEntries];
  u32_be count;
  u32_be state;
};
GUEST_SIZE(StateTable, 9608);

// Handler functor vtables (slot 0 calls them). Each is copied whole (six
// words) into the machine.
struct HandlerVtables {
  // Does nothing (sub_821611F0).
  static constexpr uint32_t kEmpty = 0x82006954;
  // Calls word 2 with r3 word 1.
  static constexpr uint32_t kMember = 0x820116F0;
  // Calls word 2 with r3 word 1 plus word 3.
  static constexpr uint32_t kAdjusted = 0x820092D4;
};

// StateTable::StateTable: count and state are left.
inline void ConstructStateTable(StateTable* machine) {
  for (StateEntry& entry : machine->entries) {
    entry.key = StateKey{};
    entry.handler.object[0] = HandlerVtables::kEmpty;
    entry.handler.next_state = 0;
    entry.handler.target = guest::AddressOf(entry.handler.object);
  }
}

// StateTable::Add (sub_821062E8)
void AddState(StateTable* machine, const StateKey& key, const Handler& handler);

// In `state`, on `message`, call guest `function` on the machine's owner,
// then go to `next_state` (0 stays).
struct Transition {
  static constexpr uint32_t kNoHandler = 0;
  static constexpr uint32_t kDoNothing = 0x821611F0;

  uint32_t state;
  uint32_t message;
  uint32_t function;
  uint32_t next_state;
};

// Where an adder builds a transition's functor on its guest frame and where it
// copies it (the handler StateTable::Add is handed starts 4 bytes before).
constexpr uint32_t kCallerFrame = 0;

struct FunctorSlots {
  uint16_t built;
  uint16_t copy;
};
// StateTable::Add (sub_821062E8) for each transition, as the game's adders make
// it on a guest frame of `frame_bytes` (the key at +80). A member functor gets
// its vtable, owner and function (kAdjusted also its adjustment, 0); a
// kNoHandler entry only the empty handler's vtable. The words it doesn't write
// are the frame's, copied unwritten as the originals copy them. A `frame_bytes`
// of kCallerFrame: the caller has reserved the original's frame already.
void AddTransitionsOnFrame(guest::Guest& g, StateTable* machine, uint32_t owner,
                           const Transition* transitions, const FunctorSlots* slots,
                           size_t count, uint32_t frame_bytes,
                           uint32_t vtable = HandlerVtables::kMember);
template <size_t N, size_t M>
void AddTransitionsOnFrame(guest::Guest& g, StateTable* machine, uint32_t owner,
                           const Transition (&transitions)[N], const FunctorSlots (&slots)[M],
                           uint32_t frame_bytes, uint32_t vtable = HandlerVtables::kMember) {
  static_assert(N == M, "one functor slot per transition");
  AddTransitionsOnFrame(g, machine, owner, transitions, slots, N, frame_bytes, vtable);
}
// Arrays, an int and a vtable: with the two overloads above this call picks
// the pointer one (count = the int, frame_bytes = the vtable), which ran the
// camera director's adds off its table on PC. Write the count out instead:
// (..., transitions, slots, std::size(transitions), frame_bytes, vtable).
template <size_t N, size_t M>
void AddTransitionsOnFrame(guest::Guest& g, StateTable* machine, uint32_t owner,
                           const Transition (&transitions)[N], const FunctorSlots (&slots)[M],
                           int frame_bytes, uint32_t vtable) = delete;

// The race mode's dispatcher hands each message to all the race's state
// machines, in RaceMode::Init's order. kMessageN: not identified.
struct RaceMessage {
  static constexpr uint32_t kTick = 0;  // Queued each tick once the mode is initialized.
  static constexpr uint32_t kDraw = 1;  // Queued each tick.
  static constexpr uint32_t kCourseReady = 3;
  static constexpr uint32_t kCourseDrawn = 4;
  static constexpr uint32_t kFreeStart = 5;
  static constexpr uint32_t kFreeRun = 7;
  static constexpr uint32_t kFreeRunEvent = 8;
  static constexpr uint32_t kRollingStart2 = 10;
  static constexpr uint32_t kRollingLoaded = 11;
  static constexpr uint32_t kRollingStart = 14;
  static constexpr uint32_t kRollingLoad = 15;
  static constexpr uint32_t kSetUpStage = 16;
  static constexpr uint32_t kStageLoad = 17;
  static constexpr uint32_t kCalledOff = 19;
  static constexpr uint32_t kQuit = 20;   // From the pause menu (RaceStates::ClearStep).
  static constexpr uint32_t kQuit2 = 21;  // From the pause menu (RaceStates::OnQuit2).
  static constexpr uint32_t kNextStageSet = 22;
  static constexpr uint32_t kRollingReloaded = 23;
  static constexpr uint32_t kStageEnd = 24;
  static constexpr uint32_t kRollingGo = 25;
  static constexpr uint32_t kCountdownStart = 26;
  static constexpr uint32_t kStandingStart = 27;
  static constexpr uint32_t kCountdownDone = 28;
  static constexpr uint32_t kLeftPause = 29;  // Toggles the pause.
  static constexpr uint32_t kLoaded = 31;
  static constexpr uint32_t kLoadingDone = 32;
  static constexpr uint32_t kRaceOver = 34;
  static constexpr uint32_t kAfterReplay = 36;
  static constexpr uint32_t kAfterReplayDone = 37;
  static constexpr uint32_t kAfterRaceMenu = 38;
  static constexpr uint32_t kContinue = 40;  // RaceStates::OnContinue.
  static constexpr uint32_t kNextStage = 41;
  static constexpr uint32_t kReplayAgain = 42;
  static constexpr uint32_t kReplayStart = 43;
  static constexpr uint32_t kAbort = 44;
  static constexpr uint32_t kMessage45 = 45;
  static constexpr uint32_t kDemoStart = 46;
  static constexpr uint32_t kMessage47 = 47;
  static constexpr uint32_t kEnd = 48;
  static constexpr uint32_t kLeaveRace = 49;
  static constexpr uint32_t kDone = 50;
  static constexpr uint32_t kMessage58 = 58;  // RaceCamera's.
};

// The race machines share these state numbers, named by the race states'
// tick in each.
struct RaceState {
  static constexpr uint32_t kStay = 0;
  static constexpr uint32_t kStart = 1;  // Each machine's first.
  static constexpr uint32_t kState2 = 2;
  static constexpr uint32_t kWaiting = 3;  // For a stage (after an abort too).
  static constexpr uint32_t kState4 = 4;
  static constexpr uint32_t kFreeStart = 5;
  static constexpr uint32_t kState6 = 6;
  static constexpr uint32_t kFreeRun = 7;
  static constexpr uint32_t kQuitFree = 8;
  static constexpr uint32_t kRollingStart = 10;
  static constexpr uint32_t kRollingLoad = 11;
  static constexpr uint32_t kStandingLoad = 12;
  static constexpr uint32_t kNextStage = 13;
  static constexpr uint32_t kRollingReload = 14;
  static constexpr uint32_t kStageReload = 15;
  static constexpr uint32_t kStageLoad = 16;
  static constexpr uint32_t kReplayLoad = 17;
  static constexpr uint32_t kReplaySetUp = 18;
  static constexpr uint32_t kReplayMode = 19;
  static constexpr uint32_t kCalledOff = 20;
  static constexpr uint32_t kStandingStart = 21;
  static constexpr uint32_t kCountdown = 22;
  static constexpr uint32_t kRace = 23;
  static constexpr uint32_t kPaused = 24;  // The race states': from the free run.
  static constexpr uint32_t kRacePaused = 25;
  static constexpr uint32_t kAfterRace = 26;
  static constexpr uint32_t kQuit = 27;
  static constexpr uint32_t kAfterReplay = 28;
  static constexpr uint32_t kMenuLoad = 29;
  static constexpr uint32_t kAfterRaceMenu = 30;
  static constexpr uint32_t kState31 = 31;  // After the menu, before the next stage's set-up.
  static constexpr uint32_t kAborting = 32;
  static constexpr uint32_t kDemo = 34;
  static constexpr uint32_t kUnloaded = 35;
  static constexpr uint32_t kEnding = 36;   // Ends once the screen has faded.
  static constexpr uint32_t kLeaving = 37;  // Unloads on kDone.
  static constexpr uint32_t kRunning = 38;  // The scene's and the camera's: the race shown.
};

struct CarOverlays;  // race_overlays.h

struct RaceOverlaysMachine {
  static constexpr int kOverlays = 25;

  StateTable machine;
  ptr<CarOverlays> overlays[kOverlays];  // Each car's overlays.
};

// RaceOverlaysMachine::Init (sub_8215C618)
void InitRaceOverlaysMachine(guest::Guest& g, RaceOverlaysMachine* machine);

// A mode's dispatcher (GameMessages::Dispatch): its state machines and a
// ring of queued messages.
struct Message {
  u32_be id;
  u32_be arguments[2];
};
GUEST_SIZE(Message, 12);

struct MessageDispatcher {
  static constexpr uint32_t kQueue = 50;

  u32_be handlers[50];
  u32_be handler_count;
  Message queue[kQueue];
  u32_be queued;
  u32_be read;
};
GUEST_OFFSET(MessageDispatcher, queue, 204);
GUEST_OFFSET(MessageDispatcher, queued, 804);
GUEST_SIZE(MessageDispatcher, 812);

// Arguments 0.
void QueueMessage(MessageDispatcher* dispatcher, uint32_t message);
// GameMessages::Dispatch (sub_82106478), from subtick's wrapper.
void GameMessagesDispatch(guest::Guest& g, MessageDispatcher* dispatcher);

// Added after the others.
void AddMessageHandler(MessageDispatcher* dispatcher, StateTable* machine);

// Mode::Create's types.
struct ModeTypes {
  static constexpr uint32_t kRace = 1;
  static constexpr uint32_t kGarage = 2;
  static constexpr uint32_t kBoot = 3;
  static constexpr uint32_t kTitle = 4;
  static constexpr uint32_t kParkingArea = 5;
  static constexpr uint32_t kType6 = 6;
  static constexpr uint32_t kType7 = 7;
  static constexpr uint32_t kType8 = 8;
  static constexpr uint32_t kType9 = 9;
  static constexpr uint32_t kType10 = 10;
  static constexpr uint32_t kNone = 11;
  static constexpr uint32_t kType12 = 12;
};

struct NextMode {
  uint8_t change;
  uint8_t unknown_1[3];
  u32_be mode;
};
GUEST_SIZE(NextMode, 8);

// ModeDelegate::Invoke (slot 0) calls `function` with r3 the answer, r4
// object + adjustment.
struct ModeDelegate {
  static constexpr uint32_t kVtable = 0x8200A330;

  u32_be vtable;
  u32_be object;
  u32_be function;
  u32_be adjustment;
};
GUEST_SIZE(ModeDelegate, 16);

// A mode's own state machines follow it.
struct Mode {
  static constexpr uint32_t kSetUpSlot = 0;
  static constexpr uint32_t kEndSlot = 1;
  static constexpr uint32_t kNextModeSlot = 6;
  static constexpr uint32_t kDeleteSlot = 7;

  u32_be vtable;
  u32_be member;  // Points at member_vtable's object (the next-mode delegate).
  u32_be member_vtable;
  u32_be delegate_object;
  u32_be delegate_function;
  u32_be delegate_adjustment;
  uint8_t unknown_24[8];
  u32_be member2_vtable;
  MessageDispatcher messages;

  MessageDispatcher* dispatcher() { return &messages; }
};
GUEST_SIZE(Mode, 848);
GUEST_OFFSET(Mode, member2_vtable, 32);
GUEST_OFFSET(Mode, messages, 36);

// The app's first state (slot 10 Modes::Tick) and the mode running.
struct Modes {
  u32_be vtable;
  ptr<Mode> mode;
};
GUEST_SIZE(Modes, 8);

void ConstructModes(Modes* modes, uint32_t owner);
// Modes::Tick (sub_82107A38), from subtick's wrapper: `layer` the frame layer.
void ModesTick(guest::Guest& g, Modes* modes, uint32_t layer);
// Mode::NextModeThunk on the mode.
void SetNextModeDelegate(Mode* mode);

// The boot mode's: +9608 the movie started.
struct ScreenMachine {
  StateTable machine;
  u32_be unknown_9608[8];
};
GUEST_SIZE(ScreenMachine, 9640);

// ScreenMachine::ScreenMachine (boot_mode.cpp)
void ConstructScreenMachine(guest::Guest& g, ScreenMachine* machine);

// The race camera modes' base. CameraTarget::Track copies the target each
// update. The target's last 16 bytes lie past the 336 bytes the cameras' base
// class sets up, where each camera's own fields start.
struct GameObject {
  u32_be vtable;
  uint8_t unknown_4[12];
  u32_be car;  // A vehicle, or 0.
  u32_be viewport;
  uint8_t unknown_24[8];
  CameraTarget target;
};
GUEST_SIZE(GameObject, 352);
GUEST_OFFSET(GameObject, vtable, 0);
GUEST_OFFSET(GameObject, target, 32);

// The chase camera (mode 0), also inside the TV cameras.
struct GameObject384 {
  GameObject object;
  Vector unknown_352;
  f32_be unknown_368;  // 0.0 from ChaseCamera::Place.
  u32_be view_angle;  // Index into its angle table to start at.
  track_route::Place track_place;  // When placed.
  u32_be reset_behind;  // Set by button 0x80.
};
GUEST_SIZE(GameObject384, 384);
GUEST_OFFSET(GameObject384, object, 0);
GUEST_OFFSET(GameObject384, reset_behind, 380);

// The hood camera (mode 2); the cockpit camera's base.
struct GameObject1104 {
  GameObject object;
  uint8_t unknown_352[736];  // Set up by sub_820BFB20 when the camera starts.
  Vector unknown_1088;
};
GUEST_SIZE(GameObject1104, 1104);
GUEST_OFFSET(GameObject1104, object, 0);

struct Buffer28 {
  u32_be vtable;
  u32_be first_path;  // Loaded camera paths, first and last.
  u32_be last_path;
  i32_be unknown_12;
  i32_be unknown_16;
  u32_be block;  // 32 KB, freed by Buffer28::Free.
  u32_be unknown_24;
};
GUEST_SIZE(Buffer28, 28);
GUEST_OFFSET(Buffer28, vtable, 0);
GUEST_OFFSET(Buffer28, block, 20);

// An XPR loaded from the archive for a UI movie (the rival logo's).
struct XPRHolder {
  enum Flags : uint32_t {
    kReleased = 0x1,    // ReleaseXpr.
    kMade = 0x2,        // InitXpr.
    kRequesting = 0x4,  // While LoadXpr asks the archive.
    kCreating = 0x8,    // While the load's callback makes the XPR.
    kLoaded = 0x10,
  };

  i32_be unknown_0;  // -1 from InitXpr and ReleaseXpr.
  XPR xpr;
  u32_be flags;
  MovieTexture textures[2];
  u32_be previous[2];        // UiMovie::SetTexture's answer.
  u32_be slots[2];           // 3 and 4.
};
GUEST_SIZE(XPRHolder, 72);
GUEST_OFFSET(XPRHolder, xpr, 4);
GUEST_OFFSET(XPRHolder, flags, 28);
GUEST_OFFSET(XPRHolder, textures, 32);
GUEST_OFFSET(XPRHolder, previous, 56);
GUEST_OFFSET(XPRHolder, slots, 64);

// A rival's logo, shown by the scripted camera in the rival intro.
// RivalLogo::Draw is in race_hud.cpp.
struct RivalLogo {
  enum Flags : uint32_t {
    kClosed = 0x1,
    kMade = 0x2,     // Made and not opened since.
    kOpening = 0x4,  // Play shows it once its movie or texture is loaded.
    kShown = 0x8,
    kFinished = 0x10,
  };

  i32_be which;  // -1 for none.
  u32_be flags;
  u32_be movie_key;  // In the movie table.
  u32_be name;       // What the movie plays.
  u32_be asset;
  XPRHolder texture;  // Logo 0 only: the rival's texture.
  uint8_t unknown_92[4];
};
GUEST_SIZE(RivalLogo, 96);
GUEST_OFFSET(RivalLogo, movie_key, 8);
GUEST_OFFSET(RivalLogo, texture, 20);


// The TV cameras (mode 4): trackside camera zones, and a chase camera kept
// running inside.
struct Member13360 {
  GameObject object;
  i32_be last_slice;   // The car's slice in its zone's range at the last step.
  u32_be ahead_slice;  // Just past the path's stretch, the way the car went.
  i32_be zone;  // In use, -1 for none.
  uint8_t unknown_364[4];
  ViewportView view;  // TvCamera::Step.
  u32_be unknown_448;  // Not 0: the other kind of TV camera (sub_82150D70).
  u32_be zone_count;
  RouteRange ranges[40];
  Buffer28 buffers[4];
  uint8_t unknown_43128[8];
  GameObject384 unknown_43136;
};
GUEST_SIZE(Member13360, 43520);
GUEST_OFFSET(Member13360, object, 0);
GUEST_OFFSET(Member13360, last_slice, 352);
GUEST_OFFSET(Member13360, zone, 360);
GUEST_OFFSET(Member13360, view, 368);
GUEST_OFFSET(Member13360, unknown_448, 448);
GUEST_OFFSET(Member13360, buffers, 43016);
GUEST_OFFSET(Member13360, ranges, 456);

// The scripted camera (mode 5): the race intros and the rival intro cutscene.
struct Member56896 {
  GameObject object;
  i32_be animation;  // -1 for none.
  u32_be shot_frame;
  u32_be shot;       // Steps when a shot ends.
  FixedList<16, FadeCue> fades;
  FixedList<16, ScriptedShot> shots;
  u32_be pad_lock;  // Set while its pad handler runs (sub_82154230).
  RivalLogo logo;
};
GUEST_SIZE(Member56896, 10856);
GUEST_OFFSET(Member56896, object, 0);
GUEST_OFFSET(Member56896, animation, 352);
GUEST_OFFSET(Member56896, shot, 360);
GUEST_OFFSET(Member56896, fades, 364);
GUEST_OFFSET(Member56896, shots, 952);
GUEST_OFFSET(Member56896, pad_lock, 10756);
GUEST_OFFSET(Member56896, logo, 10760);

// A shot of the race start's camera (mode 3).
struct Entry20 {
  union {
    u32_be words[5];
    struct {
      u32_be viewport;
      u32_be vehicle;
      u32_be frames;    // Counted up while it shows.
      f32_be unknown_12;  // From the car's spec (IntroCamera::MakeShot).
      u32_be phase;     // 0 showing, 3 done.
    };
  };
};
GUEST_SIZE(Entry20, 20);
GUEST_OFFSET(Entry20, words, 0);

struct Member67760 {
  GameObject object;
  FixedList<16, Entry20> list;
  u32_be unknown_748;
  u32_be unknown_752;
  u32_be unknown_756;
};
GUEST_SIZE(Member67760, 760);
GUEST_OFFSET(Member67760, object, 0);
GUEST_OFFSET(Member67760, list, 352);

// One of race mode 2's eight camera zones (race_mode_zones.cpp): a car on
// the route range, past the speed and on the side, sets the zone off.
struct Block1104 {
  RouteRange range;     // From the zone's start (RouteRange::InitAt).
  f32_be unknown_1064;  // The speed (km/h) the car must be above.
  u32_be side;          // 0: left of the route's line, 1: right of it.
  Vector unknown_1072;  // A point (w 1).
  f32_be unknown_1088;  // 3.0.
  uint8_t unknown_1092[12];
};
GUEST_SIZE(Block1104, 1104);
// The zones' set-up for the followed vehicle (sub_82290970) and their tick
// (sub_82290E38, flush-to-zero off first), race_mode_zones.cpp.
void RaceModeZonesSetUp(guest::Guest& g, Block1104* zones, uint32_t vehicle);
void RaceModeZonesTick(guest::Guest& g, Block1104* zones);
GUEST_OFFSET(Block1104, unknown_1072, 1072);

// The cockpit camera (mode 1).
struct CockpitCameraObject {
  GameObject1104 camera;
  f32_be look_angle;  // Radians, from the pad's look stick (+-60 degrees).
  uint8_t unknown_1108[12];
};
GUEST_SIZE(CockpitCameraObject, 1120);

// Member56896::Member56896 (sub_82106BC8)
void ConstructScriptedCamera(Member56896* camera);
void Buffer28Reset(guest::Guest& g, Buffer28* buffer);
// Buffer28::Free (sub_821506B8): its block freed.
void Buffer28Free(guest::Guest& g, Buffer28* buffer);
void ScriptedNextCamera(game::Member56896* scripted);
void ScriptedPreviousCamera(game::Member56896* scripted);
void TvCameraTrack(guest::Guest& g, game::Member13360* tv, uint32_t place);
// ChaseCamera::Start (sub_82152620), HoodCamera::Start (sub_82152D30), the
// mode 3 camera's (sub_82156F08) and TvCameras::Start (sub_82153280).
void ChaseCameraStart(guest::Guest& g, GameObject384* chase, uint32_t viewport, uint32_t car);
void HoodCameraStart(guest::Guest& g, GameObject1104* hood, uint32_t viewport, uint32_t car);
void IntroCameraStart(guest::Guest& g, Member67760* intro, uint32_t viewport, uint32_t car);
void TvCamerasStart(guest::Guest& g, Member13360* tv, uint32_t viewport, uint32_t car);

// The race mode's member and the race camera (game/race_camera.h). One camera
// mode object (two in split screen) is active.
struct RaceModeMember {
  u32_be vtable;
  uint8_t unknown_4[12];
  StateTable machine;
  u32_be start_view;     // RaceCamera::Start.
  u32_be camera_mode;    // RaceCamera::SetMode.
  u32_be saved_view;     // Put back by RaceCamera::Restore.
  u32_be followed_racer; // 0 or 1.
  uint8_t unknown_9640[8];
  GameObject1104 hood_cameras[2];  // Mode 2, one per player.
  CockpitCameraObject cockpit_camera;  // Mode 1.
  GameObject384 chase_camera;      // Mode 0.
  Member13360 tv_cameras;          // Mode 4.
  Member56896 scripted_camera;     // Mode 5.
  uint8_t unknown_67736[8];
  Member67760 unknown_camera;      // Mode 3 (not identified).
  uint8_t unknown_68504[8];
  ptr<GameObject> active_cameras[2];  // One per player.
  uint8_t unknown_68520[8];
  Block1104 unknown_68528[8];
  i32_be unknown_77360;
  u32_be unknown_77364;
  u32_be unknown_77368;
  u32_be unknown_77372;
  i32_be zone_ticks;  // The zone camera's stage 3 count (to 90).
  uint8_t unknown_77380[12];
  u32_be followed_controller;  // Low byte: the control record the race camera reads.
  uint8_t unknown_77396[12];
};
GUEST_SIZE(RaceModeMember, 77408);
GUEST_OFFSET(RaceModeMember, vtable, 0);
GUEST_OFFSET(RaceModeMember, machine, 16);
GUEST_OFFSET(RaceModeMember, start_view, 9624);
GUEST_OFFSET(RaceModeMember, followed_racer, 9636);
GUEST_OFFSET(RaceModeMember, hood_cameras, 9648);
GUEST_OFFSET(RaceModeMember, cockpit_camera, 11856);
GUEST_OFFSET(RaceModeMember, chase_camera, 12976);
GUEST_OFFSET(RaceModeMember, tv_cameras, 13360);
GUEST_OFFSET(RaceModeMember, scripted_camera, 56880);
GUEST_OFFSET(RaceModeMember, unknown_camera, 67744);
GUEST_OFFSET(RaceModeMember, active_cameras, 68512);
GUEST_OFFSET(RaceModeMember, unknown_68528, 68528);
GUEST_OFFSET(RaceModeMember, unknown_77360, 77360);
GUEST_OFFSET(RaceModeMember, followed_controller, 77392);


// Set up by RaceSceneMachine::Init.
struct RaceSceneMachine {
  StateTable machine;
  u32_be paused;
};
GUEST_OFFSET(RaceSceneMachine, paused, 9608);
GUEST_SIZE(RaceSceneMachine, 9612);

// Set up by RaceFlow::Init. Drives each racer by its pad or its AI driver.
struct RaceFlow {
  StateTable machine;
  u32_be step;           // Bit 0 set by the players' updates (RaceFlow::PlayerUpdate).
  u32_be first_player;   // Pad index (0).
  u32_be second_player;  // Pad index (1; 0 in play mode 6).
};
GUEST_OFFSET(RaceFlow, step, 9608);
GUEST_OFFSET(RaceFlow, first_player, 9612);
GUEST_OFFSET(RaceFlow, second_player, 9616);
GUEST_SIZE(RaceFlow, 9620);

struct RaceProgress;  // race_states.h

// Set up by RaceStates::Init; handlers and ticks in race_states.cpp.
struct RaceStates {
  StateTable machine;
  u32_be step;   // Cleared by ClearStep, set by OnQuit2.
  u32_be phase;  // The state's step in most ticks.
  u32_be ticks;  // A loading wait, the countdown.
  u32_be unknown_9620;
  ptr<RaceProgress> progress;
  u32_be still_ticks;  // Ticks no racer touched anything (RacersStill).
  u32_be unknown_9632;
  u32_be settled;      // The standing start's racers settled.
  u32_be settle_ticks;
};
GUEST_OFFSET(RaceStates, step, 9608);
GUEST_OFFSET(RaceStates, ticks, 9616);
GUEST_OFFSET(RaceStates, progress, 9624);
GUEST_OFFSET(RaceStates, still_ticks, 9628);
GUEST_OFFSET(RaceStates, settle_ticks, 9640);
GUEST_SIZE(RaceStates, 9644);

// A linked race's peer car state as the peer sent it, by race time
// (RaceWorld::StageStep).
struct LinkCarState {
  uint8_t unknown_0[16];  // Not written by StageStep; copied as they stand.
  u32_be time;            // Race time in milliseconds; -1 none (an empty slot).
  uint8_t input[20];      // The car's CarInput (vehicle.h).
  u32_be items;           // Its result's item word (RaceEntryPart +784).
  f32_be rotation[4];     // The body's rotation.
  f32_be position[3];
};
GUEST_SIZE(LinkCarState, 72);
GUEST_OFFSET(LinkCarState, time, 16);
GUEST_OFFSET(LinkCarState, items, 40);
GUEST_OFFSET(LinkCarState, position, 60);

// Set up by RaceWorld::Init.
struct RaceWorldMachine {
  static constexpr int kLinkHistory = 30;

  StateTable machine;
  u32_be ticking;  // Set: RaceWorld::Tick runs the item and stage steps.
  LinkCarState link_applied;  // The state last put on the peer's car.
  LinkCarState link_history[kLinkHistory];  // States received, waiting for their time.
  u32_be link_history_count;
  u32_be link_last_time;  // The last received state's time, -1 none.
};
GUEST_OFFSET(RaceWorldMachine, ticking, 9608);
GUEST_OFFSET(RaceWorldMachine, link_applied, 9612);
GUEST_OFFSET(RaceWorldMachine, link_history, 9684);
GUEST_OFFSET(RaceWorldMachine, link_history_count, 11844);
GUEST_SIZE(RaceWorldMachine, 11852);

// Mode::Create's type 1. Each state machine is the first part of one of the
// race's objects.
struct RaceMode {
  Mode mode;
  StateTable course_setup;  // Set up by sub_8214FE68.
  uint8_t unknown_10456[56];
  RaceModeMember member;
  RaceSceneMachine scene_machine;  // RaceSceneMachine::Init.
  RaceFlow race_flow;              // RaceFlow::Init.
  RaceStates states;               // RaceStates::Init.
  RaceWorldMachine world;  // RaceWorld::Init (sub_82172BE8).
  StateTable machine_128648;  // Set up by sub_8216C590.
  uint8_t unknown_138256[12];
  StateTable machine_138268;  // Set up by sub_82175238.
  XPR xpr;
  uint8_t unknown_147900[28];
  RaceOverlaysMachine overlays;
  StateTable machine_157636;
  u32_be initialized;  // Set by RaceMode::Init.
};
GUEST_SIZE(RaceMode, 167248);
GUEST_OFFSET(RaceMode, course_setup, 848);
GUEST_OFFSET(RaceMode, member, 10512);
GUEST_OFFSET(RaceMode, scene_machine, 87920);
GUEST_OFFSET(RaceMode, race_flow, 97532);
GUEST_OFFSET(RaceMode, states, 107152);
GUEST_OFFSET(RaceMode, world, 116796);
GUEST_OFFSET(RaceMode, machine_128648, 128648);
GUEST_OFFSET(RaceMode, machine_138268, 138268);
GUEST_OFFSET(RaceMode, xpr, 147876);
GUEST_OFFSET(RaceMode, overlays, 147928);
GUEST_OFFSET(RaceMode, machine_157636, 157636);
GUEST_OFFSET(RaceMode, initialized, 167244);

// Mode::Create's type 8, never made in play.
struct ModeType8Member {
  uint8_t unknown_0[9792];
  ScreenMachine screen_9792;
  uint8_t unknown_19432[112];
  uint8_t unknown_19544[10844];
  uint8_t unknown_30388[524];
  uint8_t unknown_30912[11040];
  uint8_t unknown_41952[788];
  uint8_t unknown_42740[15252];
  ScreenMachine screen_57992;
  ScreenMachine screen_67632;
  ScreenMachine screen_77272;
  uint8_t unknown_86912;
  uint8_t unknown_86913[3];
  u32_be unknown_86916;
};
GUEST_SIZE(ModeType8Member, 86920);
GUEST_OFFSET(ModeType8Member, screen_9792, 9792);
GUEST_OFFSET(ModeType8Member, unknown_19544, 19544);
GUEST_OFFSET(ModeType8Member, unknown_30388, 30388);
GUEST_OFFSET(ModeType8Member, unknown_30912, 30912);
GUEST_OFFSET(ModeType8Member, unknown_41952, 41952);
GUEST_OFFSET(ModeType8Member, unknown_42740, 42740);
GUEST_OFFSET(ModeType8Member, screen_57992, 57992);
GUEST_OFFSET(ModeType8Member, screen_67632, 67632);
GUEST_OFFSET(ModeType8Member, screen_77272, 77272);
GUEST_OFFSET(ModeType8Member, unknown_86912, 86912);

struct ModeType8 {
  Mode mode;
  ModeType8Member member;
};
GUEST_SIZE(ModeType8, 87768);

// Types 2, 4 to 7, 9, 10 and 12.
struct Mode852 {
  Mode mode;
  u32_be unknown_848;
};
GUEST_SIZE(Mode852, 852);
// The mode whose +32 member is `member`: that is `this` for Interrupt,
// ForceExit and Resume.
inline Mode852* Mode852OfMember(uint32_t member) {
  return guest::At<Mode852>(member - uint32_t(offsetof(Mode, member2_vtable)));
}

// Writable. RaceMode::ModeAfterRace sets up the endings here.
struct BootMovies {
  static constexpr uint32_t kCount = 5;
  static constexpr uint32_t kEnd = 10;  // A movie id that ends the list.

  u32_be movies[kCount];
  u32_be next_mode;  // Once the movies are done.
  u32_be skippable;  // A button ends the movie.
  u32_be index;      // The next movie.
};
GUEST_SIZE(BootMovies, 32);
constexpr uint32_t kBootMovies = 0x826B588C;

struct BootMachine {
  StateTable machine;
  u32_be movie_started;
};
GUEST_SIZE(BootMachine, 9612);

// Type 3.
struct BootMode {
  Mode mode;
  BootMachine machine;
};
GUEST_SIZE(BootMode, 10460);

// Boot::WaitForMovie (sub_82107D80; boot_mode.cpp), from title_screen.cpp's
// wrapper.
void BootWaitForMovie(guest::Guest& g, BootMachine* machine, MessageDispatcher* dispatcher);

// StateTable::Handle (sub_82106410): moves the table to the message's next
// state, if its entry has one; the entry back.
Handler* StateTableHandleMessage(StateTable* machine, const Message* message);
// Bgm::Load (sub_82106540), from custom music's wrapper: the sound manager's
// answer back.
uint32_t BgmLoadBanks(guest::Guest& g, uint32_t kind, uint32_t name, uint32_t flag);

}  // namespace game
