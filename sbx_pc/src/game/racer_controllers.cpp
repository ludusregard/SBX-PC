// Native racer controllers (--native_racer_controllers): car input records,
// replay recording, pad reading through the action mappers, and the race flow
// steps that drive each car by player or AI.
//
// Records are built in a local whose last two bytes are 0. The game's builders
// never write them (the original copies two stack bytes into the car's record
// and the replay), and nothing reads them.

#include <cmath>
#include <cstdint>

#include "base/settings.h"
#include "game/ai_drivers.h"
#include "game/data_tables.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/race_camera.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/vehicle.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_racer_controllers, true, "Overrides", "Race",
                 "Racer controllers and replay recording.");
SBX_SETTING_BOOL(brake_to_reverse, false, "Game", "ITC",
                 "Brake held at a stop engages reverse; throttle while backing up brakes.");

namespace {
using game::AiDriverSetup;

using game::ActionMapperEntry;
using game::CarInput;
using game::ControlMap;
using game::InputRecording;
using game::Message;
using game::MessageDispatcher;
using game::PhysicalPad;
using game::RaceData;
using game::RaceRacer;
using game::RaceRacers;
using game::RaceFlow;
using game::SaveData;
using game::Stage;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;

constexpr int kCarInputCount = 7;  // One per car.
constexpr uint32_t kCarInputBytes = 20;

constexpr uint32_t kCurrentStage = uint32_t(-1);
constexpr uint32_t kSplitScreenMode = 6;  // RaceData::play_mode

// RaceData::camera_flags also holds the replay flags.
constexpr uint32_t kReplaying = 0x40;
constexpr uint32_t kReplayEnded = 0x20000;

// Vehicle::owner_flags player bits.
constexpr uint32_t kFirstPlayersCar = 0x1;
constexpr uint32_t kSecondPlayersCar = 0x80;

// RaceRacer::flags of an AI racer that races, else it's held.
constexpr uint32_t kRacing = 0x10;
constexpr uint32_t kRacingHeld = 0x4000;

// Virtual slots: owner -> input manager, manager -> physical pad.
constexpr uint32_t kOwnerInputSlot = 9;
constexpr uint32_t kManagerPhysicalPadSlot = 5;

// Action mapper virtual slots.
constexpr uint32_t kHeldSlot = 8;
constexpr uint32_t kPressedSlot = 10;
constexpr uint32_t kFiredSlot = 12;
constexpr uint32_t kAnalogRawSlot = 14;
constexpr uint32_t kAnalogSlot = 5;

constexpr float kZero = 0.0f;  // [0x82000A24]

// Messages the pad reader posts.
constexpr uint32_t kPauseMessage = 29;
constexpr uint32_t kSecondPlayerPauseMessage = 30;
constexpr uint32_t kRaceEndMessage = 34;

bool On() { return SBX_GET(native_racer_controllers); }

RaceData* Race() { return At<RaceData>(*At<u32_be>(game::kRaceData)); }

RaceRacer* RacerAt(int i) {
  return At<RaceRacers>(*At<u32_be>(game::kRaceRacers))->racers[i].get();
}

int RacerCount(Guest& g) { return game::RaceRacerCount(); }

game::Vehicle* VehicleOf(Guest& g, uint32_t racer) {
  return game::VehicleGet(racer);
}

using game::QueueMessage;

// The current stage's first word, via a stack copy.
uint32_t StageWord(Guest& g, guest::StackFrame& frame) {
  Stage* copy = At<Stage>(frame.Local(80));
  game::StagesCopy(g, copy, &Race()->stages, kCurrentStage);
  return copy->unknown_0;
}

bool StageIsType2Or3(Guest& g) {
  return Race()->stages.IsType2Or3(kCurrentStage);
}

// --- Car input records ---

// CarInputs::Create
void CreateInputs(Guest& g) {
  auto* records = At<u32_be>(game::kCarInputs);
  for (int i = 0; i < kCarInputCount; i++) {
    records[i] = g.Call(sub_8258C000, kCarInputBytes);  // operator new
    game::ClearCarInput(At<CarInput>(records[i]));                   // CarInput::Clear
  }
}

// InputRecording::HasRoom, Append
InputRecording* RecordingOf(uint32_t player) {
  return Element<InputRecording>(*At<u32_be>(game::kInputRecordingsHolder), player);
}

bool RecordingHasRoom(uint32_t player) {
  return RecordingOf(player)->count < InputRecording::kMaxRecords;
}

bool RecordingAppend(const CarInput* record, uint32_t player) {
  InputRecording* recording = RecordingOf(player);
  const uint32_t count = recording->count;
  if (count >= InputRecording::kMaxRecords) {
    return false;
  }
  recording->records[count] = *record;
  ++RecordingOf(player)->count;
  return true;
}

// InputRecording::Next: count is the cursor during playback.
bool RecordingNext(CarInput* record, uint32_t player) {
  InputRecording* recording = RecordingOf(player);
  const uint32_t count = recording->count;
  if (count >= InputRecording::kMaxRecords) {
    return false;
  }
  *record = recording->records[count];
  ++RecordingOf(player)->count;
  return true;
}

// --- Pads through the action mappers ---

ActionMapperEntry* EntryOf(uint32_t player) {
  const uint32_t controller = At<u32_be>(game::kPlayerControllers)[player];
  return Element<ActionMapperEntry>(game::kActionMappers, controller);
}

union Answer {
  u32_be word;
  f32_be value;
};

enum QueryKind : uint32_t {
  kHeld = 0,
  kPressed = 1,
  kFired = 2,
  kAnalogRaw = 3,  // 0 to 32,767
  kAnalog = 4,     // float
};

// PlayerInput::Read: a disabled mapper reads 0; unknown kinds leave `out` alone.
void Read(Guest& g, uint32_t player, uint32_t id, uint32_t kind, Answer* out) {
  ActionMapperEntry* entry = EntryOf(player);
  const bool disabled = entry->disabled == 1;
  const auto bit = [&](uint32_t slot) -> uint32_t {
    return disabled ? 0 : g.CallVirtual(entry->mapper.get(), slot, id) & 0xFF;
  };
  switch (kind) {
    case kHeld:
      out->word = bit(kHeldSlot);
      break;
    case kPressed:
      out->word = bit(kPressedSlot);
      break;
    case kFired:
      out->word = bit(kFiredSlot);
      break;
    case kAnalogRaw:
      out->word = disabled ? 0 : g.CallVirtual(entry->mapper.get(), kAnalogRawSlot, id);
      break;
    case kAnalog: {
      float value = kZero;
      if (!disabled) {
        g.CallVirtual(entry->mapper.get(), kAnalogSlot, id);
        g.ctx.fpscr.disableFlushMode();
        value = float(g.ctx.f1.f64);
      }
      out->value = value;
      break;
    }
    default:
      break;
  }
}

// Per control: one action, or an axis of two (first negated if nonzero, else
// second), and Control's return value.
struct ControlActions {
  uint32_t first;
  uint32_t second;  // 0 none
  bool answer;
};
constexpr ControlActions kControls[31] = {
    {0, 0, false},     {155, 156, true},  {154, 153, true},  {155, 0, true},
    {156, 0, true},    {153, 0, true},    {154, 0, true},    {159, 0, true},
    {158, 0, true},    {160, 0, true},    {157, 0, true},    {152, 0, true},
    {151, 0, true},    {163, 0, false},   {164, 0, false},   {161, 0, true},
    {162, 0, true},    {165, 0, true},    {169, 170, false}, {168, 167, false},
    {169, 0, false},   {170, 0, false},   {167, 0, false},   {168, 0, false},
    {166, 0, true},    {173, 174, false}, {172, 171, false}, {173, 0, false},
    {174, 0, false},   {171, 0, false},   {172, 0, false},
};

// PlayerInput::Control
bool Control(Guest& g, uint32_t player, uint32_t control, uint32_t kind, Answer* out) {
  if (control > 30) {
    return false;
  }
  const ControlActions& actions = kControls[control];
  if (actions.first == 0) {
    return actions.answer;
  }
  Read(g, player, actions.first, kind, out);
  if (actions.second != 0) {
    uint32_t second_kind = kind;
    if (kind <= kFired) {
      if (int32_t(out->word) != 0) {
        return actions.answer;
      }
    } else if (kind == kAnalogRaw) {
      if (int32_t(out->word) != 0) {
        out->word = 0u - uint32_t(out->word);
        return actions.answer;
      }
    } else if (kind == kAnalog) {
      g.ctx.fpscr.disableFlushMode();
      const double value = float(out->value);
      if (value != double(kZero)) {
        out->value = float(-value);
        return actions.answer;
      }
    } else {
      return actions.answer;
    }
    Read(g, player, actions.second, second_kind, out);
  }
  return actions.answer;
}

// Pad::IsConnected, Pad::IsWheel
PhysicalPad* PadOf(Guest& g, ActionMapperEntry* entry, guest::StackFrame& frame) {
  const uint32_t index_word = frame.Local(80);
  *At<u32_be>(index_word) = entry->mapper->player;
  void* manager = At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kInputOwner)), kOwnerInputSlot));
  return At<PhysicalPad>(g.CallVirtual(manager, kManagerPhysicalPadSlot, index_word));
}

bool PadIsConnected(Guest& g, ActionMapperEntry* entry) {
  guest::StackFrame frame(g.ctx, 96);
  return (PadOf(g, entry, frame)->flags & PhysicalPad::kConnected) != 0;
}

bool PadIsWheel(Guest& g, ActionMapperEntry* entry) {
  guest::StackFrame frame(g.ctx, 112);
  return (PadOf(g, entry, frame)->capabilities.subtype & PhysicalPad::kWheelSubtype) != 0;
}

// --- Pad reader ---

// The game's multiplies wrap at 32 bits.
int32_t Times(int32_t a, int32_t b) { return int32_t(uint32_t(a) * uint32_t(b)); }

constexpr int32_t kFull = 32767;

// Throttle, brake, handbrake: x1.1, 5,000 dead zone, rescaled.
int32_t Pedal(int32_t answer) {
  int32_t v = Times(answer, 110) / 100;
  if (v > kFull) {
    v = kFull;
  }
  v -= 5000;
  if (v < 0) {
    return 0;
  }
  v = Times(v, kFull) / 27767;
  return v > kFull ? kFull : v;
}

int32_t Steering(int32_t answer, int32_t scale, int32_t dead_zone) {
  const int32_t v = Times(scale, answer) / 100;
  int32_t t;
  if (v >= 0) {
    t = v - dead_zone;
    if (t < 0) {
      return 0;
    }
  } else {
    t = v + dead_zone;
    if (t > 0) {
      return 0;
    }
  }
  const int32_t scaled = Times(t, kFull) / (kFull - dead_zone);
  return scaled > kFull ? kFull : scaled < -kFull ? -kFull : scaled;
}

// Look stick: reversed, 7,500 dead zone each side.
int32_t Look(int32_t answer) {
  int32_t v = Times(answer, -110) / 100;
  v = v > kFull ? kFull : v < -kFull ? -kFull : v;
  int32_t t;
  if (v >= 0) {
    t = v - 7500;
    if (t < 0) {
      return 0;
    }
  } else {
    t = v + 7500;
    if (t > 0) {
      return 0;
    }
  }
  const int32_t scaled = Times(t, kFull) / 25267;
  return scaled > kFull ? kFull : scaled < -kFull ? -kFull : scaled;
}

void PostPause(CarInput* record, uint32_t player, MessageDispatcher* dispatcher) {
  record->flags = record->flags | 0x1000;
  if (player == 1) {
    QueueMessage(dispatcher, kSecondPlayerPauseMessage);
  }
  QueueMessage(dispatcher, kPauseMessage);
}

// ControlMap::buttons indices.
enum MapAction : int {
  kMapSteering = 0,
  kMapThrottle = 1,
  kMapBrake = 2,
  kMapHandbrake = 3,
  kMapLook = 12,
  kMapPause = 14,
};

struct ButtonFlag {
  int action;
  uint32_t kind;
  uint32_t flag;
};
constexpr ButtonFlag kButtonFlags[] = {
    {6, kPressed, CarInput::kShiftUp}, {7, kPressed, CarInput::kShiftDown},
    {4, kHeld, CarInput::kReverse},    {5, kPressed, 0x40},
    {8, kHeld, 0x80},                  {9, kHeld, 0x100},
    {10, kHeld, 0x20000},              {13, kPressed, CarInput::kNitrous},
};

// Source flags: digital if Control answered, else analog.
constexpr uint32_t kDigitalThrottle = 0x08000000, kAnalogThrottle = 0x04000000;
constexpr uint32_t kDigitalBrake = 0x20000000, kAnalogBrake = 0x10000000;
constexpr uint32_t kDigitalHandbrake = 0x80000000, kAnalogHandbrake = 0x40000000;
constexpr uint32_t kAnalogSteering = 0x01000000;
constexpr uint32_t kThrottleOn = 0x4, kBrakeOn = 0x8, kHandbrakeOn = 0x8000;

// --brake_to_reverse: below 1 km/h, the brake held without throttle backs up
// (the reverse flag, no brake). Backing up (gear -1), the brake keeps backing
// up and throttle above 1 km/h is full brake. Only the record's values change,
// so replays and online play see what the car did.
void BrakeToReverse(Guest& g, CarInput* record, uint32_t racer) {
  const game::Vehicle* vehicle = VehicleOf(g, racer);
  const float kmh = std::fabs(game::VehicleSpeedKmh(vehicle));
  const bool braking = int16_t(record->brake) != 0;
  const bool throttle = int16_t(record->throttle) != 0;
  const auto reverse = [record] {
    record->flags = (record->flags | CarInput::kReverse) & ~kBrakeOn;
    record->brake = 0;
  };
  if (vehicle->dynamics.gear == -1) {
    if (throttle && kmh >= 1.0f) {
      record->flags = (record->flags | kBrakeOn) & ~kThrottleOn;
      record->brake = int16_t(kFull);
      record->throttle = 0;
    } else if (braking) {
      reverse();
    }
  } else if (braking && !throttle && kmh < 1.0f) {
    reverse();
  }
}

// PlayerControl::ReadPad: a disconnected or held pad reads nothing and asks
// for a pause. Returns whether it paused.
uint32_t ReadPad(Guest& g, CarInput* record, uint32_t racer, uint32_t player,
                 MessageDispatcher* dispatcher, uint32_t may_pause) {
  guest::StackFrame frame(g.ctx, 288);
  ActionMapperEntry* entry = EntryOf(player);
  SaveData* save = game::SaveDataOf(0);
  const uint8_t* feel = &save->options.feels[0][0] + 3 * player;
  save = game::SaveDataOf(0);
  const ControlMap* map = &save->options.maps[0] + 2 * player;
  uint32_t paused = 0;
  Answer answer;
  Answer button;
  answer.word = 0;
  button.word = 0;
  game::ClearCarInput(record);  // CarInput::Clear
  bool check_pad = true;
  if (Race()->play_mode == kSplitScreenMode) {
    Stage* copy = At<Stage>(frame.Local(96));
    game::StagesCopy(g, copy, &Race()->stages, kCurrentStage);
    check_pad = copy->unknown_0 == 1;
  }
  if (check_pad) {
    const u32_be* holds = At<u32_be>(game::kPadReadHolds);
    if (!PadIsConnected(g, entry) || holds[0] != 0 || holds[1] != 0) {
      if (may_pause != 0) {
        PostPause(record, player, dispatcher);
      }
      return 1;
    }
  }
  if (PadIsWheel(g, entry)) {
    record->kind = int8_t(CarInput::kWheel);
  }
  const auto control = [&](int action, uint32_t kind, Answer* out) {
    return Control(g, player, map->buttons[action], kind, out);
  };
  const auto source = [&](bool answered, uint32_t digital, uint32_t analog) {
    record->flags = record->flags | (answered ? digital : analog);
  };
  source(control(kMapThrottle, kAnalogRaw, &answer), kDigitalThrottle, kAnalogThrottle);
  answer.word = uint32_t(Pedal(int32_t(answer.word)));
  record->throttle = int16_t(answer.word);
  if (int16_t(record->throttle) != 0) {
    record->flags = record->flags | kThrottleOn;
  }
  record->throttle_feel = int8_t(feel[1]);
  source(control(kMapBrake, kAnalogRaw, &answer), kDigitalBrake, kAnalogBrake);
  answer.word = uint32_t(Pedal(int32_t(answer.word)));
  record->brake = int16_t(answer.word);
  if (int16_t(record->brake) != 0) {
    record->flags = record->flags | kBrakeOn;
  }
  record->brake_feel = int8_t(feel[2]);
  // Steering: control 1 (left stick axis) first, else the map's action.
  const bool wheel = record->kind == int8_t(CarInput::kWheel);
  const int32_t dead_zone = wheel ? 1000 : 5000;
  const int32_t scale = wheel ? -130 : -110;
  answer.word = 0;
  Control(g, player, 1, kAnalogRaw, &answer);
  if (int32_t(answer.word) != 0) {
    record->flags = record->flags | CarInput::kDigitalSteering;
  } else {
    source(control(kMapSteering, kAnalogRaw, &answer), CarInput::kDigitalSteering,
           kAnalogSteering);
  }
  answer.word = uint32_t(Steering(int32_t(answer.word), scale, dead_zone));
  record->steering = int16_t(answer.word);
  record->steering_feel = int8_t(feel[0]);
  source(control(kMapHandbrake, kAnalogRaw, &answer), kDigitalHandbrake, kAnalogHandbrake);
  answer.word = uint32_t(Pedal(int32_t(answer.word)));
  record->handbrake = int16_t(answer.word);
  if (int16_t(record->handbrake) != 0) {
    record->flags = record->flags | kHandbrakeOn;
  }
  source(control(kMapLook, kAnalogRaw, &answer), CarInput::kDigitalSteering, kAnalogSteering);
  answer.word = uint32_t(Look(int32_t(answer.word)));
  record->look = int16_t(answer.word);
  for (const ButtonFlag& flag : kButtonFlags) {
    control(flag.action, flag.kind, &button);
    if (int32_t(button.word) != 0) {
      record->flags = record->flags | flag.flag;
    }
  }
  if (SBX_GET(brake_to_reverse)) {
    BrakeToReverse(g, record, racer);
  }
  control(kMapPause, kPressed, &button);
  if (int32_t(button.word) != 0 && may_pause != 0) {
    PostPause(record, player, dispatcher);
    paused = 1;
  }
  // AiDriver::Of takes the racer by address.
  *At<u32_be>(frame.Local(88)) = racer;
  const uint32_t driver = AddressOf(game::AiDriverOf(*At<guest::i32_be>(frame.Local(88))));
  game::AiDriverUpdateIdle(g, At<game::AiDriver>(driver));  // AiDriver::FollowPlayer
  return paused;
}

// --- One car's record ---

// RaceData::camera_flags. kRecordsHeld (RaceFlags::kStarted) freezes every
// car's record.
constexpr uint32_t kRecordsHeld = 0x100;
constexpr uint32_t kRecording = 0x20;
constexpr uint32_t kReplayFlag = 0x80;  // RaceFlags::kReplay
constexpr uint32_t kCareerPlay = 1;     // RaceData::play_mode
// Map action 10; the first player's releases count in unknown_827864[0].
constexpr uint32_t kCountedButton = 0x20000;
// Flags a replayed record keeps from the pad (map buttons 5 and 8).
constexpr uint32_t kPadFlagsKept = 0xC0;
// Car +3888 bit: record cleared, not read.
constexpr uint32_t kCarNotDriven = 0x400;
constexpr int kMapButton5 = 5;
constexpr uint32_t kButton5Flag = 0x40;

CarInput* RecordOf(uint32_t vehicle) {
  return At<CarInput>(*Element<u32_be>(game::kCarInputs, vehicle & 0xFF));
}

bool RecordsHeld() { return (Race()->camera_flags & kRecordsHeld) != 0; }

// RacerControl::DriveByAi. The record is built in the original's 160-byte
// frame (+112), copied to +80 and from there to the car's record: the two
// bytes the AI's clear leaves (+18) are the frame's.
void DriveByAi(Guest& g, uint32_t vehicle, uint32_t stop) {
  guest::StackFrame frame(g.ctx, 160);
  if (RecordsHeld()) {
    return;
  }
  CarInput* built = At<CarInput>(frame.Local(112));
  game::AiDriverDriveCar(g, built, int32_t(vehicle), int32_t(stop));
  CarInput* input = At<CarInput>(frame.Local(80));
  *input = *built;
  *RecordOf(vehicle) = *input;
}

void DriveByAi(Guest& g, uint32_t vehicle, bool hold) { DriveByAi(g, vehicle, hold ? 1u : 0u); }

// RacerControl::DriveByAiWithPad: AI plus the player's button 5 and look stick.
// On the original's 192-byte frame: the record built at +128 and copied to
// +96 (its two bytes at +18 the frame's), the answers at +80 and +84. Control
// 0 or > 30 leaves an answer unwritten, and it's read as the frame holds it.
void DriveByAiWithPad(Guest& g, uint32_t vehicle, uint32_t stop, uint32_t player) {
  guest::StackFrame frame(g.ctx, 192);
  if (RecordsHeld()) {
    return;
  }
  CarInput* built = At<CarInput>(frame.Local(128));
  game::AiDriverDriveCar(g, built, int32_t(vehicle), int32_t(stop));
  CarInput* input = At<CarInput>(frame.Local(96));
  *input = *built;
  const SaveData* save = game::SaveDataOf(0);
  const ControlMap* map = &save->options.maps[0] + 2 * player;
  Answer* button = At<Answer>(frame.Local(80));
  Answer* look = At<Answer>(frame.Local(84));
  Control(g, player, map->buttons[kMapButton5], kPressed, button);
  uint32_t flags = input->flags;
  if (int32_t(button->word) != 0) {
    flags |= kButton5Flag;
  }
  const bool answered = Control(g, player, map->buttons[kMapLook], kAnalogRaw, look);
  input->flags = flags | (answered ? CarInput::kDigitalSteering : kAnalogSteering);
  input->look = int16_t(Look(int32_t(look->word)));
  *RecordOf(vehicle) = *input;
}

// PlayerControl::Update: a replay replaces the pad record but keeps its look
// and kPadFlagsKept. Returns ReadPad's answer, 0 when held or cleared. The
// record is the original's 192-byte frame's (+80): copied in only for the
// career's first player, and the clears leave its two bytes at +18 as the
// frame held them.
uint32_t PlayerControlUpdate(Guest& g, uint32_t record, uint32_t vehicle, uint32_t player,
                             uint32_t dispatcher, uint32_t may_pause) {
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t local = frame.Local(80);
  CarInput& input = *At<CarInput>(local);
  game::Vehicle* car_vehicle = game::VehicleGet(int32_t(vehicle));
  const game::Car& car = Race()->racers.records[record].car;
  if (RecordsHeld()) {
    return 0;
  }
  if (car.unknown_3892 == 0 && car_vehicle->dynamics.automatic != 0) {
    car_vehicle->dynamics.automatic = 0;
  }
  const auto career_first_player = [&]() {
    return Race()->play_mode == kCareerPlay && (Race()->camera_flags & kReplayFlag) == 0 &&
           player == 0;
  };
  bool was_held = false;
  if (career_first_player()) {
    input = *RecordOf(vehicle);
    was_held = (input.flags & kCountedButton) != 0;
  }
  if ((car.unknown_3888 & kCarNotDriven) != 0) {
    game::CarInputClear(&input);
    *RecordOf(vehicle) = input;
    return 0;
  }
  // Subtick's wrapper sits on ReadPad.
  const uint32_t answer = g.Call(sub_8215DBF8, local, vehicle, player, dispatcher,
                                 may_pause);  // PlayerControl::ReadPad
  const uint32_t flags = Race()->camera_flags;
  if ((flags & kReplaying) != 0) {
    const uint32_t kept = input.flags & kPadFlagsKept;
    const int16_t look = input.look;
    if (!RecordingNext(&input, player)) {
      Race()->camera_flags = Race()->camera_flags | kReplayEnded;
    }
    input.look = look;
    input.flags = (input.flags & ~kPadFlagsKept) | kept;
  } else if ((flags & kRecording) != 0) {
    RecordingAppend(&input, player);
  }
  if (career_first_player() && was_held && (input.flags & kCountedButton) == 0) {
    Race()->unknown_827864[0] = Race()->unknown_827864[0] + 1;
  }
  *RecordOf(vehicle) = input;
  return answer;
}

// RaceFlow::ClearAllRecords. The cleared record is the original's 144-byte
// frame's (+80); the two bytes the clear leaves (+18) are copied as it holds them.
uint32_t ClearAllRecords(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);
  CarInput* input = At<CarInput>(frame.Local(80));
  game::CarInputClear(input);
  for (int i = 0; i < game::RaceRacerCount(); i++) {
    *RecordOf(RacerAt(i)->vehicle) = *input;
  }
  return 1;
}

// --- Race flow steps ---

uint32_t PlayerUpdate(Guest& g, RaceRacer* racer, uint32_t player, uint32_t dispatcher,
                      bool may_pause) {
  return PlayerControlUpdate(g, uint32_t(racer->record), racer->vehicle, player, dispatcher,
                             may_pause ? 1u : 0u);
}

// RaceFlow::OnSetUp: returns whether the stage is of type 2 or 3.
bool OnSetUp(Guest& g, RaceFlow* flow) {
  CreateInputs(g);
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t stage_word = StageWord(g, frame);
  if (StageIsType2Or3(g)) {
    return true;
  }
  if (Race()->play_mode == kSplitScreenMode && stage_word != 1) {
    return false;
  }
  flow->step = flow->step | 1;
  return false;
}

// RaceFlow::HoldAll
uint32_t HoldAll(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so DriveByAi's frame sits as it did.
  for (int i = 0; i < RacerCount(g); i++) {
    DriveByAi(g, RacerAt(i)->vehicle, true);
  }
  return 1;
}

// RaceFlow::AllByAi: player cars still read the look stick and button 5.
uint32_t AllByAi(Guest& g, RaceFlow* flow, uint32_t argument) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, so its callees' frames sit as they did.
  for (int i = 0; i < RacerCount(g); i++) {
    const uint32_t racer = RacerAt(i)->vehicle;
    const uint32_t cars = VehicleOf(g, racer)->owner_flags;
    if ((cars & (kFirstPlayersCar | kSecondPlayersCar)) != 0) {
      const uint32_t player = (cars & kFirstPlayersCar) != 0 ? flow->first_player : flow->second_player;
      DriveByAiWithPad(g, racer, 1u, player);
    } else {
      DriveByAi(g, racer, true);
    }
  }
  return 1;
}

// RaceFlow::OnState16
uint32_t OnState16(Guest& g, RaceFlow* flow, uint32_t argument) {
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t stage_word = StageWord(g, frame);
  if (StageIsType2Or3(g) || (Race()->play_mode == kSplitScreenMode && stage_word != 1)) {
    return ClearAllRecords(g);
  }
  return HoldAll(g);
}

// RaceFlow::OnState34: returns the last racer count read.
uint32_t OnState34(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so DriveByAi's frame sits as it did.
  int count = RacerCount(g);
  for (int i = 0; i < count; i++) {
    const uint32_t racer = RacerAt(i)->vehicle;
    const bool hold = (VehicleOf(g, racer)->owner_flags & kFirstPlayersCar) == 0;
    DriveByAi(g, racer, hold);
    count = RacerCount(g);
  }
  return uint32_t(count);
}

// RaceFlow::PlayersAndHeldAi, PlayersAndAi: the second player may pause only
// when the first didn't.
uint32_t PlayersAndAi(Guest& g, RaceFlow* flow, uint32_t dispatcher, bool ai_may_race) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, so its callees' frames sit as they did.
  uint32_t first_paused = 0;
  for (int i = 0; i < RacerCount(g); i++) {
    RaceRacer* racer = RacerAt(i);
    const uint32_t cars = VehicleOf(g, racer->vehicle)->owner_flags;
    racer = RacerAt(i);
    if ((cars & kFirstPlayersCar) != 0) {
      first_paused = PlayerUpdate(g, racer, flow->first_player, dispatcher, true);
    } else if ((cars & kSecondPlayersCar) != 0) {
      PlayerUpdate(g, racer, flow->second_player, dispatcher, first_paused == 0);
    } else {
      bool hold = true;
      if (ai_may_race) {
        const uint32_t flags = racer->flags;
        hold = (flags & kRacing) == 0 || (flags & kRacingHeld) != 0;
      }
      DriveByAi(g, racer->vehicle, hold);
    }
  }
  return 1;
}

// RaceFlow::PlayersAndAiNoPause
uint32_t PlayersAndAiNoPause(Guest& g, RaceFlow* flow, uint32_t dispatcher) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, so its callees' frames sit as they did.
  for (int i = 0; i < RacerCount(g); i++) {
    const uint32_t cars = VehicleOf(g, RacerAt(i)->vehicle)->owner_flags;
    RaceRacer* racer = RacerAt(i);
    if ((cars & kFirstPlayersCar) != 0) {
      PlayerUpdate(g, racer, flow->first_player, dispatcher, false);
    } else if ((cars & kSecondPlayersCar) != 0) {
      PlayerUpdate(g, racer, flow->second_player, dispatcher, false);
    } else {
      DriveByAi(g, racer->vehicle, (racer->flags & kRacingHeld) != 0);
    }
  }
  return 1;
}

// RaceFlow::OnState22: after the finish.
uint32_t OnState22(Guest& g, RaceFlow* flow, uint32_t argument) {
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t stage_word = StageWord(g, frame);
  if (StageIsType2Or3(g) || (Race()->play_mode == kSplitScreenMode && stage_word != 1)) {
    return PlayersAndAiNoPause(g, flow, argument);
  }
  return AllByAi(g, flow, argument);
}

// RaceFlow::OnState23: the race itself.
uint32_t OnState23(Guest& g, RaceFlow* flow, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t stage_word = StageWord(g, frame);
  uint32_t result;
  if (Race()->play_mode == kSplitScreenMode && stage_word != 1) {
    result = PlayersAndAiNoPause(g, flow, AddressOf(dispatcher));
  } else {
    result = PlayersAndAi(g, flow, AddressOf(dispatcher), true);
  }
  RaceData* race = Race();
  if ((race->camera_flags & kReplayEnded) != 0) {
    race->camera_flags = race->camera_flags & ~kReplayEnded;
    if ((Race()->camera_flags & kReplaying) != 0) {
      QueueMessage(dispatcher, kRaceEndMessage);
    }
  }
  return result;
}


}  // namespace

void game::RacerDriveByAi(Guest& g, uint32_t vehicle, uint32_t stop) {
  DriveByAi(g, vehicle, stop);
}

// PlayerControl::ReadPad (sub_8215DBF8), from subtick's wrapper: r3 record,
// r4 racer, r5 player, r6 dispatcher, r7 may pause.
void hooks::NativeRacerControllers_ReadPad(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8215DBF8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = ReadPad(g, At<CarInput>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                       At<MessageDispatcher>(ctx.r6.u32), ctx.r7.u32);
}

#define SBX_CONTROLLERS_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);

// --- Car input records ---

namespace game {

// CarInputs::Destroy
void CarInputsDestroy(Guest& g) {
  for (int i = 0; i < kCarInputCount; i++) {
    g.Call(sub_8258C868, At<u32_be>(game::kCarInputs)[i]);  // operator delete
  }
}

// AiDriver::Setup: the guest callees take their values by address.
void AiDriverSetup(Guest& g, uint32_t racer, int32_t item, bool hold) {
  guest::StackFrame frame(g.ctx, 128);
  *At<u32_be>(frame.Local(80)) = racer;
  const uint32_t driver = (AddressOf(game::AiDriverOf(*At<i32_be>((frame.Local(80))))));  // AiDriver::Of
  game::AiDriverReset(At<game::AiDriver>(driver));
  const uint32_t profile = item >= 0 ? (AddressOf(game::DataItem(item))) : 0;  // DataTables::Item
  game::AiDriverSetParams(At<game::AiDriver>(driver), profile);
  if (hold) {
    game::AiDriverResetControl(At<game::AiDriver>(driver));
  } else {
    game::AiDriverStartRace(At<game::AiDriver>(driver));
  }
}

}  // namespace game

// CarInputs::Create
extern "C" REX_FUNC(sub_821023E0) {
  SBX_CONTROLLERS_FALLBACK(sub_821023E0)
  CreateInputs(g);
}

// CarInputs::Destroy
extern "C" REX_FUNC(sub_82102488) {
  SBX_CONTROLLERS_FALLBACK(sub_82102488)
  game::CarInputsDestroy(g);
}

// InputRecording::HasRoom: r3 player. Append: r3 record, r4 player.
extern "C" REX_FUNC(sub_82102AF0) {
  SBX_CONTROLLERS_FALLBACK(sub_82102AF0)
  ctx.r3.u64 = RecordingHasRoom(ctx.r3.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82102B30) {
  SBX_CONTROLLERS_FALLBACK(sub_82102B30)
  ctx.r3.u64 = RecordingAppend(At<CarInput>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// InputRecording::Next: r3 record, r4 player.
extern "C" REX_FUNC(sub_82102BB0) {
  SBX_CONTROLLERS_FALLBACK(sub_82102BB0)
  ctx.r3.u64 = RecordingNext(At<CarInput>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// --- Pads ---

// PlayerInput::Read: r3 player, r4 action id, r5 kind, r6 &answer.
extern "C" REX_FUNC(sub_821024D8) {
  SBX_CONTROLLERS_FALLBACK(sub_821024D8)
  Read(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<Answer>(ctx.r6.u32));
}

// PlayerInput::Control: r3 player, r4 control, r5 kind, r6 &answer.
extern "C" REX_FUNC(sub_82102610) {
  SBX_CONTROLLERS_FALLBACK(sub_82102610)
  ctx.r3.u64 = Control(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<Answer>(ctx.r6.u32)) ? 1 : 0;
}

// Pad::IsConnected, Pad::IsWheel: r3 mapper entry.
extern "C" REX_FUNC(sub_8209F478) {
  SBX_CONTROLLERS_FALLBACK(sub_8209F478)
  ctx.r3.u64 = PadIsConnected(g, At<ActionMapperEntry>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8209F4F0) {
  SBX_CONTROLLERS_FALLBACK(sub_8209F4F0)
  ctx.r3.u64 = PadIsWheel(g, At<ActionMapperEntry>(ctx.r3.u32)) ? 1 : 0;
}

// --- One car's record ---

// RacerControl::DriveByAi: r3 vehicle index, r4 stop.
extern "C" REX_FUNC(sub_8215D8B8) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D8B8)
  DriveByAi(g, ctx.r3.u32, ctx.r4.u32);
}

// RacerControl::DriveByAiWithPad: r4 vehicle, r5 stop, r6 player (r3 unread).
extern "C" REX_FUNC(sub_8215D738) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D738)
  DriveByAiWithPad(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// PlayerControl::Update: r3 racer record, r4 vehicle, r5 player, r6 dispatcher,
// r7 may pause.
extern "C" REX_FUNC(sub_8215E390) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E390)
  ctx.r3.u64 = PlayerControlUpdate(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// RaceFlow::ClearAllRecords (r3, r4 unread).
extern "C" REX_FUNC(sub_8215D540) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D540)
  ctx.r3.u64 = ClearAllRecords(g);
}

// --- Race flow steps ---

// RaceFlow::OnSetUp: r3 race flow.
extern "C" REX_FUNC(sub_8215D678) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D678)
  ctx.r3.u64 = OnSetUp(g, At<RaceFlow>(ctx.r3.u32)) ? 1 : 0;
}

// RaceFlow::OnEnd
extern "C" REX_FUNC(sub_8215D538) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D538)
  game::CarInputsDestroy(g);
}

// RaceFlow::HoldAll
extern "C" REX_FUNC(sub_8215D960) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D960)
  ctx.r3.u64 = HoldAll(g);
}

// RaceFlow::OnHold, OnState7: r3 race flow.
extern "C" REX_FUNC(sub_8215DAE0) {
  SBX_CONTROLLERS_FALLBACK(sub_8215DAE0)
  ctx.r3.u64 = HoldAll(g);
}

extern "C" REX_FUNC(sub_8215E808) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E808)
  ctx.r3.u64 = PlayersAndAi(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32, false);
}

// RaceFlow::AllByAi: r3 race flow, r4 passed on.
extern "C" REX_FUNC(sub_8215D9B8) {
  SBX_CONTROLLERS_FALLBACK(sub_8215D9B8)
  ctx.r3.u64 = AllByAi(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32);
}

// RaceFlow::OnState16, OnState22: r3 race flow, r4 passed on.
extern "C" REX_FUNC(sub_8215DAE8) {
  SBX_CONTROLLERS_FALLBACK(sub_8215DAE8)
  ctx.r3.u64 = OnState16(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8215E810) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E810)
  ctx.r3.u64 = OnState22(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32);
}

// RaceFlow::PlayersAndAiNoPause: r3 race flow, r4 dispatcher.
extern "C" REX_FUNC(sub_8215E748) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E748)
  ctx.r3.u64 = PlayersAndAiNoPause(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32);
}

// RaceFlow::OnState34
extern "C" REX_FUNC(sub_8215DB88) {
  SBX_CONTROLLERS_FALLBACK(sub_8215DB88)
  ctx.r3.u64 = OnState34(g);
}

// RaceFlow::PlayersAndHeldAi, PlayersAndAi: r3 race flow, r4 dispatcher.
extern "C" REX_FUNC(sub_8215E598) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E598)
  ctx.r3.u64 = PlayersAndAi(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32, false);
}

extern "C" REX_FUNC(sub_8215E668) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E668)
  ctx.r3.u64 = PlayersAndAi(g, At<RaceFlow>(ctx.r3.u32), ctx.r4.u32, true);
}

// RaceFlow::OnState23: r3 race flow, r4 dispatcher.
extern "C" REX_FUNC(sub_8215E8A8) {
  SBX_CONTROLLERS_FALLBACK(sub_8215E8A8)
  ctx.r3.u64 = OnState23(g, At<RaceFlow>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// AiDriver::Setup: r3 &racer, r4 &item id, r5 &hold.
extern "C" REX_FUNC(sub_8216EEA0) {
  SBX_CONTROLLERS_FALLBACK(sub_8216EEA0)
  AiDriverSetup(g, *At<u32_be>(ctx.r3.u32), int32_t(*At<guest::i32_be>(ctx.r4.u32)),
                *At<u32_be>(ctx.r5.u32) != 0);
}
