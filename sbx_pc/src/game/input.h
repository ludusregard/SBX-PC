// The input layer and the per-player action mappers (actions 151 to 180).
//
// The input manager owns four physical pads, five logical pads (0-3 bound to
// their controllers, 4 "any pad" bound to the other four), five input
// processors and five lists of listener processors updated from each logical
// pad. Each action mapper reads its player's logical pad and listener into 30
// raw values, then runs each through a response curve and on/off thresholds.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/std_types.h"
#include "game/vehicle.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// --- The input layer ---

// A logical pad's values as stick directions and button bits. A button is
// held above one half.
struct InputProcessor {
  static constexpr int kButtons = 32;

  u32_be vtable;
  uint8_t unknown_4[12];
  f32_be dead_zones[4];   // For the sticks' values (0.5, 0.5, 0, 0).
  Vector sticks[2];       // The pad's values 0-3 and 4-7.
  Vector normalized[2];   // Each value past its dead zone, scaled back to -1 to 1.
  Vector directions[2];   // The first two normalized values as a unit vector.
  f32_be lengths[2];
  f32_be buttons[kButtons];  // The pad's values 8 to 39.
  u32_be pressed;
  u32_be released;
  u32_be held;
  i32_be repeat_delay;    // Ticks.
  i32_be repeat_period;
  i32_be held_ticks[kButtons];
  uint8_t unknown_412[4];
};
GUEST_OFFSET(InputProcessor, dead_zones, 16);
GUEST_OFFSET(InputProcessor, sticks, 32);
GUEST_OFFSET(InputProcessor, normalized, 64);
GUEST_OFFSET(InputProcessor, directions, 96);
GUEST_OFFSET(InputProcessor, lengths, 128);
GUEST_OFFSET(InputProcessor, buttons, 136);
GUEST_OFFSET(InputProcessor, pressed, 264);
GUEST_OFFSET(InputProcessor, held, 272);
GUEST_OFFSET(InputProcessor, repeat_delay, 276);
GUEST_OFFSET(InputProcessor, held_ticks, 284);
GUEST_SIZE(InputProcessor, 416);

// A pad's values (vtable slot 1): sticks -1 to 1, triggers and buttons 0 to 1.
struct PadValues {
  static constexpr int kCount = 40;
  f32_be values[kCount];
};
GUEST_SIZE(PadValues, 160);

// A pad (physical or logical) whose values add into a logical pad's.
struct PadBinding {
  uint8_t enabled;
  uint8_t unknown_1[3];
  u32_be pad;
};
GUEST_SIZE(PadBinding, 8);

struct LogicalPad {
  u32_be vtable;
  PadBinding bindings[4];
  PadValues values;
};
GUEST_OFFSET(LogicalPad, values, 36);
GUEST_SIZE(LogicalPad, 196);

// A rumble motor (PhysicalPad::Read ticks it down).
struct PadMotor {
  f32_be speed;
  u32_be held;   // Nonzero: the speed stays (no countdown).
  i32_be ticks;  // Left before the speed goes to 0.
};
GUEST_OFFSET(PadMotor, held, 4);
GUEST_OFFSET(PadMotor, ticks, 8);
GUEST_SIZE(PadMotor, 12);

// XINPUT_CAPABILITIES.
struct PadCapabilities {
  uint8_t type;
  uint8_t subtype;  // Bit 0x2: a wheel.
  uint8_t unknown_2[18];
};
GUEST_SIZE(PadCapabilities, 20);

struct PhysicalPad {
  static constexpr uint32_t kConnected = 0x1;
  static constexpr uint32_t kWheelSubtype = 0x2;

  u32_be vtable;
  u32_be flags;
  PadValues values;
  PadMotor motors[2];
  PadCapabilities capabilities;
};
GUEST_OFFSET(PhysicalPad, values, 8);
GUEST_OFFSET(PhysicalPad, motors, 168);
GUEST_OFFSET(PhysicalPad, capabilities, 192);
GUEST_SIZE(PhysicalPad, 212);

// Made by Input::Create.
struct InputManager {
  static constexpr int kLogicalPads = 5;
  static constexpr int kPhysicalPads = 4;
  static constexpr int kAnyPad = 4;  // The logical pad bound to the other four.

  u32_be vtable;
  u32_be unknown_4;  // The set-up's argument block's +4.
  LogicalPad logical_pads[kLogicalPads];
  PhysicalPad physical_pads[kPhysicalPads];
  uint8_t unknown_1836[4];
  InputProcessor processors[kLogicalPads];
  PtrList listeners[kLogicalPads];
  uint8_t unknown_3980[4];
};
GUEST_OFFSET(InputManager, logical_pads, 8);
GUEST_OFFSET(InputManager, physical_pads, 988);
GUEST_OFFSET(InputManager, processors, 1840);
GUEST_OFFSET(InputManager, listeners, 3920);
GUEST_SIZE(InputManager, 3984);

// The argument block Input::Create gets from the framework's set-up.
struct InputSetUp {
  u32_be dispatcher;  // The message dispatcher its handlers go to.
  u32_be unknown_4;
};

// A handler: a member functor as the message dispatcher and the state
// machines (HandlerVtables::kMember) call it.
struct MessageFunctor {
  u32_be vtable;
  u32_be object;
  u32_be target;  // The function called on the object.
};
GUEST_SIZE(MessageFunctor, 12);

// --- The input clients ---

// A client of the input layer (an action mapper is type 2).
struct ClientNode {
  u32_be vtable;
  u32_be type;
  ptr<ClientNode> next;
};
GUEST_SIZE(ClientNode, 12);

// Counts are per client type, added and bound.
struct ClientList {
  static constexpr int kTypes = 3;

  u32_be vtable;
  ptr<ClientNode> first;
  ptr<ClientNode> last;
  u32_be counts[kTypes];
  u32_be bound_counts[kTypes];
  u32_be owner;  // The input client list's.
};
GUEST_OFFSET(ClientList, counts, 12);
GUEST_OFFSET(ClientList, bound_counts, 24);
GUEST_OFFSET(ClientList, owner, 36);

// --- The action mappers ---

// An action's repeat while held (vtable slot 1: whether it fires).
struct ActionRepeat {
  u32_be vtable;
  u32_be count;   // Ticks held.
  u32_be delay;   // The first repeat is delay + period ticks after the press.
  u32_be period;
};
GUEST_SIZE(ActionRepeat, 16);

// An action's response curve (vtable slot 1: a value through it).
struct ActionCurve {
  u32_be vtable;
  f32_be center;
  f32_be dead_zone;
  f32_be maximum;
};
GUEST_SIZE(ActionCurve, 16);

// On above `on`, off at or below `off`. An action that comes on suppresses
// its linked action for that one's suppress_ticks.
struct ActionThreshold {
  f32_be on;
  f32_be off;
  u32_be suppress_ticks;
  u32_be suppressed;  // Ticks left.
  uint8_t state;
  uint8_t unknown_17[3];
};
GUEST_SIZE(ActionThreshold, 20);

constexpr int kActions = 30;
constexpr uint32_t kFirstAction = 151;
constexpr uint32_t kNoAction = 30;  // ActionMapper::IndexOf for an id out of range.

struct ActionAnalog {
  u16_be raw[kActions];
  f32_be values[kActions];
  ptr<ActionCurve> curves[kActions];
  ActionCurve curve_objects[kActions];
};
GUEST_OFFSET(ActionAnalog, values, 60);
GUEST_OFFSET(ActionAnalog, curves, 180);
GUEST_OFFSET(ActionAnalog, curve_objects, 300);
GUEST_SIZE(ActionAnalog, 780);

// Bit i is action 151 + i.
struct ActionStates {
  u32_be held;
  u32_be held_before;
  u32_be pressed;
  u32_be released;
  u32_be fired;    // Pressed, or repeating while held.
  u32_be pending;  // Fires once on the next update.
  ptr<ActionRepeat> repeats[kActions];
  ActionRepeat repeat_objects[kActions];
  ActionAnalog analog;
  ActionThreshold thresholds[kActions];
};
GUEST_OFFSET(ActionStates, repeats, 24);
GUEST_OFFSET(ActionStates, repeat_objects, 144);
GUEST_OFFSET(ActionStates, analog, 624);
GUEST_OFFSET(ActionStates, thresholds, 1404);
GUEST_SIZE(ActionStates, 2004);

// Curve kinds: 0 none, 1 a value from 0, 2 an axis about the middle.
struct ActionAnalogConfig {
  ptr<u32_be> kinds;
  ptr<u32_be> links;
};

// digital: 1 when the action comes from its threshold.
struct ActionConfig {
  ptr<u32_be> digital;
  ptr<u32_be> links;
  ActionAnalogConfig analog;
};
GUEST_SIZE(ActionConfig, 16);

// One per player, at kActionMappers.
struct ActionMapper {
  static constexpr uint32_t kClientType = 2;

  ClientNode client;
  u32_be digital[kActions];       // 1 each.
  u32_be analog_kinds[kActions];  // 1, or 2 for the six axes (actions 175 to 180).
  u32_be links[kActions];         // The action whose raw value overrides this one, 30 none.
  ActionConfig config;
  u16_be raw[kActions];           // This tick's raw values: 0 to 32,767.
  ActionStates states;
  uint8_t unknown_2452[12];
  InputProcessor listener;        // The player's buttons (a listener of its logical pad).
  ptr<PadValues> pad_values;      // The player's logical pad's values.
  uint8_t bound;
  uint8_t unknown_2885[3];
  u32_be player;                  // 0 to 3.
  u32_be input;                   // The object it was bound to (the input manager).
};
GUEST_OFFSET(ActionMapper, digital, 12);
GUEST_OFFSET(ActionMapper, analog_kinds, 132);
GUEST_OFFSET(ActionMapper, links, 252);
GUEST_OFFSET(ActionMapper, config, 372);
GUEST_OFFSET(ActionMapper, raw, 388);
GUEST_OFFSET(ActionMapper, states, 448);
GUEST_OFFSET(ActionMapper, listener, 2464);
GUEST_OFFSET(ActionMapper, pad_values, 2880);
GUEST_OFFSET(ActionMapper, bound, 2884);
GUEST_OFFSET(ActionMapper, player, 2888);
GUEST_SIZE(ActionMapper, 2896);

// Its vtable slots (r4 an action's id).
struct ActionMapperSlots {
  static constexpr uint32_t kReset = 1;
  static constexpr uint32_t kSetThreshold = 2;
  static constexpr uint32_t kSetRepeatObject = 3;
  static constexpr uint32_t kSetRepeat = 4;
  static constexpr uint32_t kAnalogValue = 5;  // The action's value through its curve (f1).
  static constexpr uint32_t kSetCurveObject = 6;
  static constexpr uint32_t kSetCurve = 7;
  static constexpr uint32_t kHeld = 8;
  static constexpr uint32_t kPressed = 10;  // Pressed this tick.
  static constexpr uint32_t kReleased = 11;
  static constexpr uint32_t kFired = 12;  // Pressed, or repeating while held.
  static constexpr uint32_t kRawMaximum = 13;
  static constexpr uint32_t kAnalogRaw = 14;
};

// One entry per controller.
struct ActionMapperEntry {
  ptr<ActionMapper> mapper;
  i32_be disabled;  // 1: every read answers 0.
};
GUEST_SIZE(ActionMapperEntry, 8);

// Writable globals.
constexpr uint32_t kInputOwner = 0x826AA858;     // ActionMappers::Init's r3.
constexpr uint32_t kInputClients = 0x826AA85C;   // The input client list.
constexpr uint32_t kActionMappers = 0x826AA860;  // 4 entries.
constexpr uint32_t kPlayerControllers = 0x826AA884;  // Each player's mapper table index.
constexpr int kMappers = 4;

// The selected set is at kActionSettingsIndex.
struct ActionSettings {
  f32_be on;
  f32_be off;
  u32_be suppress_ticks;
  u32_be repeat_delay;
  u32_be repeat_period;
  f32_be curve_center;
  f32_be curve_dead_zone;
  f32_be curve_maximum;
};
GUEST_SIZE(ActionSettings, 32);
constexpr uint32_t kActionSettingsIndex = 0x825F0B64;
constexpr uint32_t kActionSettings = 0x825F0B68;

// --- The players' input ---

// One car input a tick, up to 30 minutes. The recordings at
// [kInputRecordingsHolder] start with one per player.
struct InputRecording {
  static constexpr uint32_t kMaxRecords = 54000;

  CarInput records[kMaxRecords];
  u32_be count;
};
GUEST_SIZE(InputRecording, 1080004);
constexpr uint32_t kInputRecordingsHolder = 0x826B582C;

// Two words: while either is set the pad reader reads nothing and asks for
// the pause, as for a lost pad.
constexpr uint32_t kPadReadHolds = 0x826B7420;

// --- game/input.cpp ---

// InputProcessor::AllHeld (sub_82577D60)
bool InputProcessorAllHeld(const InputProcessor* processor, uint32_t mask);
// InputProcessor::AnyPressed (sub_82577D80): this tick.
bool InputProcessorAnyPressed(const InputProcessor* processor, uint32_t mask);
// Input::Update (sub_82099700), from subtick's wrapper.
void InputManagerUpdate(guest::Guest& g, InputManager* manager);

// --- game/racer_controllers.cpp ---

// RacerControl::DriveByAi (sub_8215D8B8): stop nonzero holds the car, unless
// the race holds the records.
void RacerDriveByAi(guest::Guest& g, uint32_t vehicle, uint32_t stop);
// PlayerInput::Control (sub_82102610): `player`'s answer for a control, of
// `kind`, into the word at `out`; whether the control counts.
bool PlayerInputControl(guest::Guest& g, uint32_t player, uint32_t control, uint32_t kind,
                        uint32_t out);
struct MessageDispatcher;  // game_modes.h
// PlayerControl::ReadPad (sub_8215DBF8; wrapped by subtick): `racer` the
// vehicle, `player` the pad. Returns whether it paused.
uint32_t PlayerControlReadPad(guest::Guest& g, CarInput* record, uint32_t racer, uint32_t player,
                              MessageDispatcher* dispatcher, uint32_t may_pause);
uint32_t InputProcessorConstruct(InputProcessor* processor);  // sub_825729F8
void CarInputsDestroy(guest::Guest& g);  // sub_82102488
void AiDriverSetup(guest::Guest& g, uint32_t racer, int32_t item, bool hold);
uint32_t ClientListCount(ClientList* list, uint32_t type, bool add);
ClientNode* ClientListFind(uint32_t type, uint32_t n);
// ActionMappers::Init (sub_8209F568)
void ActionMappersInit(guest::Guest& g, uint32_t owner, uint32_t index);
// Pad::IsConnected and Pad::IsWheel (sub_8209F478) and
// InputRecording::HasRoom (sub_82102AF0).
bool PadIsConnected(guest::Guest& g, ActionMapperEntry* entry);
bool RecordingHasRoom(uint32_t player);
InputManager* InputCreate(guest::Guest& g, const InputSetUp* setup);
bool ProcessorPressedOrRepeat(const InputProcessor* processor, uint32_t mask);
// InputProcessor::~InputProcessor (sub_82572A38)
void InputProcessorDestroy(guest::Guest& g, InputProcessor* processor);
// PhysicalPad::~PhysicalPad (sub_82577438) and InputProcessorBase::~InputProcessorBase
// (sub_825779F8): the base vtables back.
void PhysicalPadDestroy(PhysicalPad* pad);
void InputProcessorBaseDestroy(InputProcessor* processor);

// --- game/app_start_up.cpp ---

// sub_82577928: the 16-byte entry four past `*index` in `table`, copied to `out`.
void CopyTableEntry(Vector* out, const Vector* table, const guest::i32_be* index);

// ActionMapper::Unbind (sub_8210B4B0)
void ActionMapperUnbind(guest::Guest& g, ActionMapper* mapper);

// --- game/action_mappers.cpp ---

// ActionMappers::Update (sub_8210B140): the bound mappers' count back.
// ActionMapper::Update (sub_8210C4A8). Both from subtick's wrappers.
uint32_t ActionMappersUpdate(guest::Guest& g, ClientList* list);
void ActionMapperUpdate(guest::Guest& g, ActionMapper* mapper);

// PhysicalPad::Read (sub_82577498) and LogicalPad::Build (sub_82577150), for
// subtick's rereads between ticks.
void ReadPhysicalPad(guest::Guest& g, PhysicalPad* pad, uint32_t user);
void BuildLogicalPad(guest::Guest& g, LogicalPad* pad);

}  // namespace game
