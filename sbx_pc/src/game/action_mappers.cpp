// Input clients and the four action mappers. Each tick a mapper reads its
// player's pad into 30 raw values, curves and thresholds them, and builds the
// held/pressed/released/fired words.

#include <bit>
#include <cmath>
#include <cstdint>

#include <simde/x86/sse2.h>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/input.h"
#include "game/memory.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_action_mappers, true, "Overrides", "Runtime",
                 "Input clients and action mappers.");

namespace {
using game::ClientListFind;
using game::ClientListCount;

using game::ActionAnalog;
using game::ActionAnalogConfig;
using game::ActionConfig;
using game::ActionCurve;
using game::ActionMapper;
using game::ActionMapperEntry;
using game::ActionRepeat;
using game::ActionSettings;
using game::ActionStates;
using game::ActionThreshold;
using game::ClientList;
using game::ClientNode;
using game::InputProcessor;
using game::kActions;
using game::kNoAction;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

constexpr uint32_t kClientNodeVtable = 0x8206E160;
constexpr uint32_t kInputClientVtable = 0x82007E70;
constexpr uint32_t kClientListVtable = 0x8206E1A0;
constexpr uint32_t kInputClientListVtable = 0x82007EB0;
constexpr uint32_t kMapperVtable = 0x82007F10;
constexpr uint32_t kRepeatVtable = 0x82007F00;
constexpr uint32_t kCurveVtable = 0x82007F08;
constexpr uint32_t kClientList = 0x82973074;  // The last client list made.

constexpr uint32_t kMapperBytes = 2896;
constexpr uint32_t kInputClientListBytes = 52;

// The mappers' vtable slots.
constexpr uint32_t kSetThresholdSlot = 2;
constexpr uint32_t kSetRepeatSlot = 4;
constexpr uint32_t kSetCurveSlot = 7;
// The repeat and curve objects' slots.
constexpr uint32_t kResetSlot = 0;
constexpr uint32_t kStepSlot = 1;
// The input owner's (the app's), the input manager's and a pad's slots.
constexpr uint32_t kOwnerInputSlot = 9;
constexpr uint32_t kManagerLogicalPadSlot = 2;
constexpr uint32_t kManagerAddListenerSlot = 3;
constexpr uint32_t kPadValuesSlot = 1;

constexpr float kZero = 0.0f;           // [0x82000A24]
constexpr float kOne = 1.0f;            // [0x82000A20]
constexpr float kMinusOne = -1.0f;      // [0x82001BD8]
constexpr float kHalf = 0.5f;           // [0x82001BDC]
constexpr float kFullScale = 32767.0f;  // [0x82007EF0]
constexpr float kOnThreshold = 0.4f;    // [0x820029E8]
constexpr float kOffThreshold = 0.3f;   // [0x82002944]
constexpr float kAxisCenter = 16383.0f;                                  // [0x82007EFC]
constexpr float kUnsignedScale = std::bit_cast<float>(0x38000100u);    // [0x82002BB4], 1 / 32,767
constexpr float kCenteredScale = std::bit_cast<float>(0x38800200u);    // [0x82007EF8], 1 / 16,383.5
constexpr float kAxisScale = std::bit_cast<float>(0x37800100u);        // [0x82007EF4], 1 / 65,534

constexpr uint16_t kFullRaw = 32767;  // A held button's raw value.
constexpr uint32_t kRepeatDelay = 20;
constexpr uint32_t kRepeatPeriod = 3;
constexpr uint32_t kInitialRepeatPeriod = 10;  // Before the mapper's own set-up.

bool On() { return SBX_GET(native_action_mappers); }

// No flush to zero; set before float math and after each call out, as the
// original's float loads do.
void ScalarMode(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c and c - a * b, each rounded once.
float MulAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}
float NegMulSub(float a, float b, float c) {
  return -float(std::fma(double(a), double(b), -double(c)));
}

// A raw value as a float.
float RawToFloat(uint16_t raw) { return float(double(int64_t(raw))); }

// --- The input clients ---

ClientList* GlobalClientList() { return At<ClientList>(*At<u32_be>(kClientList)); }

void ConstructNode(ClientNode* node, uint32_t type) {
  node->type = type;
  node->next = nullptr;
  node->vtable = kClientNodeVtable;
}

void ConstructInputClient(ClientNode* node, uint32_t type) {
  ConstructNode(node, type);
  node->vtable = kInputClientVtable;
}

void ConstructList(ClientList* list) {
  list->first = nullptr;
  list->last = nullptr;
  for (int type = 0; type < ClientList::kTypes; type++) {
    list->counts[type] = 0;
    list->bound_counts[type] = 0;
  }
  list->vtable = kClientListVtable;
  *At<u32_be>(kClientList) = AddressOf(list);
}

void ConstructInputClientList(ClientList* list, uint32_t owner) {
  ConstructList(list);
  list->owner = owner;
  list->vtable = kInputClientListVtable;
}



uint32_t ClientListBoundCount(ClientList* list, uint32_t type, bool add) {
  if (add) {
    ++list->bound_counts[type];
  }
  return list->bound_counts[type];
}

// ClientList::Add
void ClientListAdd(ClientNode* node) {
  ClientList* list = GlobalClientList();
  if (list == nullptr) {
    return;
  }
  if (list->first == nullptr) {
    list->first = node;
  } else {
    list->last->next = node;
  }
  list->last = node;
  ++list->counts[node->type];
}

ActionMapper* FindMapper(uint32_t n) {
  return reinterpret_cast<ActionMapper*>(ClientListFind(ActionMapper::kClientType, n));
}

// --- An action mapper's stages ---

// ActionMapper::IndexOf
uint32_t IndexOf(uint32_t id) {
  const uint32_t action = id - game::kFirstAction;
  return action < uint32_t(kActions) ? action : kNoAction;
}

// ActionRepeat::Update
bool RepeatUpdate(ActionRepeat* repeat, bool held) {
  if (!held) {
    repeat->count = 0;
    return false;
  }
  bool fires = false;
  if (repeat->count >= repeat->delay && repeat->count == repeat->period + repeat->delay) {
    fires = true;
    repeat->count = repeat->delay;
  }
  ++repeat->count;
  return fires;
}

// ActionCurve::Apply
float CurveApply(const ActionCurve* curve, double value) {
  const float maximum = curve->maximum;
  const float minimum = maximum * kMinusOne;
  if (value < minimum) {
    return kMinusOne;
  }
  if (value > maximum) {
    return kOne;
  }
  const float center = curve->center;
  const float dead_zone = curve->dead_zone;
  const float low = center - dead_zone;
  if (value < low) {
    const float below = float(value - low);
    return float(below / (minimum - low)) * kMinusOne;
  }
  if (value > dead_zone + center) {
    const float high = curve->center + curve->dead_zone;
    const float above = float(value - high);
    return above / (maximum - high);
  }
  return kZero;
}

// The curve's slot 1 may be another curve's code.
float CallCurve(Guest& g, ActionCurve* curve, float value) {
  g.ctx.f1.f64 = double(value);
  g.CallVirtual(curve, kStepSlot);
  ScalarMode(g);
  return float(g.ctx.f1.f64);
}

// ActionMapper::CurveUnsigned (triggers, buttons) and CurveCentered (axes).
float CurveUnsigned(Guest& g, ActionAnalog* analog, uint32_t action, uint16_t raw) {
  ScalarMode(g);
  return CallCurve(g, analog->curves[action], RawToFloat(raw) * kUnsignedScale);
}

float CurveCentered(Guest& g, ActionAnalog* analog, uint32_t action, uint16_t raw) {
  ScalarMode(g);
  return CallCurve(g, analog->curves[action], (RawToFloat(raw) - kAxisCenter) * kCenteredScale);
}

// ActionMapper::Analog
void Analog(Guest& g, ActionAnalog* analog, const ActionAnalogConfig* config, const u16_be* raw) {
  for (uint32_t action = 0; action < uint32_t(kActions); action++) {
    const uint32_t link = config->links[action];
    uint32_t kind = config->kinds[action];
    const uint16_t value = raw[action];
    if (link < action && raw[link] != 0) {
      kind = 0;
    }
    if (kind == 0) {
      analog->raw[action] = 0;
      analog->values[action] = kZero;
    } else if (kind == 1) {
      analog->raw[action] = value;
      analog->values[action] = CurveUnsigned(g, analog, action, value);
    } else if (kind == 2) {
      analog->raw[action] = value;
      analog->values[action] = CurveCentered(g, analog, action, value);
    }
  }
}

// ActionMapper::Hysteresis
uint8_t Hysteresis(ActionStates* states, uint32_t action, double value, const ActionConfig* config) {
  if (value < 0.0) {
    value = float(value * kMinusOne);
  }
  ActionThreshold& threshold = states->thresholds[action];
  const float on = threshold.on;
  const float off = threshold.off;
  if (on == off) {
    threshold.state = off < value ? 1 : 0;
  } else if (!(on > value)) {
    threshold.state = 1;
  } else if (!(off < value)) {
    threshold.state = 0;
  }
  if (threshold.suppressed != 0) {
    threshold.state = 0;
    threshold.suppressed = threshold.suppressed - 1;
  }
  if (threshold.state != 0) {
    const uint32_t link = config->links[action];
    if (link != kNoAction) {
      ActionThreshold& linked = states->thresholds[link];
      linked.suppressed = linked.suppress_ticks;
    }
  }
  return threshold.state;
}

// ActionMapper::Words (UpdateButtons)
// The held word is built in the original's 144-byte frame (+80): its bits 30
// and 31 are never written and keep what the stack held, into states->held.
void Words(Guest& g, ActionStates* states, const ActionConfig* config, uint32_t on) {
  constexpr uint32_t kFrameBytes = 144;
  constexpr uint32_t kHeldWord = 80;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  u32_be* held_word = At<u32_be>(frame.Local(kHeldWord));
  uint32_t held = *held_word;
  for (uint32_t action = 0; action < uint32_t(kActions); action++) {
    const uint32_t bit = 1u << action;
    bool is_held = false;
    if ((on & bit) != 0 && config->digital[action] == 1) {
      const uint32_t link = config->links[action];
      is_held = !(link < action && (held >> link & 1) != 0);
    }
    held = is_held ? held | bit : held & ~bit;
  }
  *held_word = held;
  const uint32_t before = states->held | states->pending;
  states->held_before = before;
  states->held = held;
  const uint32_t changed = before ^ held;
  states->pressed = (held & changed) | states->pending;
  states->released = changed & ~held;
  states->fired = states->pressed;
  states->pending = 0;
  for (uint32_t action = 0; action < uint32_t(kActions); action++) {
    const uint32_t step = g.CallVirtual(states->repeats[action].get(), kStepSlot, held >> action & 1);
    if ((step & 0xFF) != 0) {
      states->fired = states->fired | 1u << action;
    }
  }
}

// ActionMapper::Rebuild.
// The actions' on word is built in the original's 144-byte frame (+80), its
// unused bits 30 and 31 left as the stack held them.
void Rebuild(Guest& g, ActionStates* states, ActionConfig* config, const u16_be* raw) {
  constexpr uint32_t kFrameBytes = 144;
  constexpr uint32_t kOnWord = 80;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  u32_be* on_word = At<u32_be>(frame.Local(kOnWord));
  Analog(g, &states->analog, &config->analog, raw);
  uint32_t on = *on_word;
  for (uint32_t action = 0; action < uint32_t(kActions); action++) {
    ScalarMode(g);
    if (Hysteresis(states, action, states->analog.values[action], config) != 0) {
      on |= 1u << action;
    } else {
      on &= ~(1u << action);
    }
  }
  *on_word = on;
  Words(g, states, config, on);
}

// ActionMapper::ResetWords and ResetAnalog.
void ResetWords(Guest& g, ActionStates* states) {
  for (int i = 0; i < kActions; i++) {
    g.CallVirtual(states->repeats[i].get(), kResetSlot);
  }
  states->held = 0;
  states->held_before = 0;
  states->pressed = 0;
  states->released = 0;
  states->fired = 0;
  states->pending = 0;
}

void ResetAnalog(Guest& g, ActionAnalog* analog) {
  for (int i = 0; i < kActions; i++) {
    g.CallVirtual(analog->curves[i].get(), kResetSlot);
  }
  for (int i = 0; i < kActions; i++) {
    analog->raw[i] = 0;
    analog->values[i] = kZero;
  }
}

// ActionMapper::InitRepeats and InitCurves.
void InitRepeats(Guest& g, ActionStates* states) {
  for (int i = 0; i < kActions; i++) {
    ActionRepeat* repeat = &states->repeat_objects[i];
    states->repeats[i] = repeat;
    g.CallVirtual(repeat, kResetSlot);
    repeat->delay = kRepeatDelay;
    repeat->period = kInitialRepeatPeriod;
  }
  ResetWords(g, states);
}

void InitCurves(Guest& g, ActionAnalog* analog) {
  for (int i = 0; i < kActions; i++) {
    ActionCurve* curve = &analog->curve_objects[i];
    analog->curves[i] = curve;
    g.CallVirtual(curve, kResetSlot);
    curve->center = kZero;
    curve->dead_zone = kZero;
    curve->maximum = kOne;
  }
  ResetAnalog(g, analog);
}

// ActionMapper::ResetStages.
void ResetStages(Guest& g, ActionStates* states) {
  InitRepeats(g, states);
  InitCurves(g, &states->analog);
  for (ActionThreshold& threshold : states->thresholds) {
    threshold.on = 0.0f;
    threshold.off = 0.0f;
    threshold.suppress_ticks = 0;
    threshold.suppressed = 0;
    threshold.state = 0;
  }
}

// --- An action mapper's settings and reads (its vtable slots) ---

// ActionMapper::SetThreshold, SetRepeat and SetCurve
uint32_t SetThreshold(ActionMapper* mapper, uint32_t id, double on, double off,
                      uint32_t suppress_ticks) {
  const uint32_t action = IndexOf(id);
  if (action != kNoAction) {
    ActionThreshold& threshold = mapper->states.thresholds[action];
    threshold.on = float(on);
    threshold.suppress_ticks = suppress_ticks;
    threshold.off = float(off);
    threshold.suppressed = 0;
    threshold.state = 0;
  }
  return action;
}

uint32_t SetRepeat(ActionMapper* mapper, uint32_t id, uint32_t delay, uint32_t period) {
  const uint32_t action = IndexOf(id);
  if (action != kNoAction) {
    ActionRepeat& repeat = mapper->states.repeat_objects[action];
    repeat.delay = delay;
    repeat.period = period;
  }
  return action;
}

uint32_t SetCurve(ActionMapper* mapper, uint32_t id, double center, double dead_zone,
                  double maximum) {
  const uint32_t action = IndexOf(id);
  if (action != kNoAction) {
    ActionCurve& curve = mapper->states.analog.curve_objects[action];
    curve.center = float(center);
    curve.dead_zone = float(dead_zone);
    curve.maximum = float(maximum);
  }
  return action;
}

// ActionMapper::Held, Pressed and Fired.
bool TestAction(uint32_t word, uint32_t id) {
  const uint32_t action = IndexOf(id);
  return action != kNoAction && (word >> action & 1) != 0;
}

// ActionMapper::AnalogRaw
uint16_t AnalogRaw(ActionMapper* mapper, uint32_t id) {
  const uint32_t action = IndexOf(id);
  return action != kNoAction ? uint16_t(mapper->states.analog.raw[action]) : 0;
}

// --- An action mapper made and set up ---

// Each action's link: the opposite direction of the same stick.
uint32_t LinkOf(int action) {
  switch (action) {
    case 2: return 3;
    case 3: return 2;
    case 4: return 5;
    case 5: return 4;
    case 16: return 17;
    case 17: return 16;
    case 18: return 19;
    case 19: return 18;
    case 20: return 21;
    case 21: return 20;
    case 22: return 23;
    case 23: return 22;
    default: return kNoAction;
  }
}

// The six axes (actions 24 to 29) have centered curves.
constexpr int kFirstAxis = 24;

// ActionMapper::ActionMapper
void ConstructMapper(Guest& g, ActionMapper* mapper, uint32_t player) {
  ConstructInputClient(&mapper->client, ActionMapper::kClientType);
  mapper->client.vtable = kMapperVtable;
  ActionStates& states = mapper->states;
  for (ActionRepeat& repeat : states.repeat_objects) {
    repeat.vtable = kRepeatVtable;
  }
  for (ActionCurve& curve : states.analog.curve_objects) {
    curve.vtable = kCurveVtable;
  }
  game::InputProcessorConstruct(&mapper->listener);
  mapper->player = player;
  mapper->bound = 0;
  ResetStages(g, &states);
  for (int i = 0; i < kActions; i++) {
    mapper->digital[i] = 1;
    mapper->analog_kinds[i] = i >= kFirstAxis ? 2 : 1;
    mapper->links[i] = LinkOf(i);
    ActionThreshold& threshold = states.thresholds[i];
    threshold.on = kOnThreshold;
    threshold.off = kOffThreshold;
    threshold.suppress_ticks = 0;
    threshold.suppressed = 0;
    threshold.state = 0;
    states.repeat_objects[i].delay = kRepeatDelay;
    states.repeat_objects[i].period = kRepeatPeriod;
    ActionCurve& curve = states.analog.curve_objects[i];
    curve.center = kZero;
    curve.dead_zone = kZero;
    curve.maximum = kOne;
  }
  mapper->config.digital = mapper->digital;
  mapper->config.links = mapper->links;
  mapper->config.analog.kinds = mapper->analog_kinds;
  mapper->config.analog.links = mapper->links;
  ResetWords(g, &states);
  ResetAnalog(g, &states.analog);
}

// ActionMapper::Bind. The input manager's slots take the player's index by
// address, a stack word.
void Bind(Guest& g, ActionMapper* mapper, uint32_t input) {
  mapper->input = input;
  const uint32_t player = mapper->player;
  if (player <= 3) {
    // The original's frame words for each player.
    static constexpr uint32_t kListenerWord[4] = {104, 96, 88, 80};
    guest::StackFrame frame(g.ctx, 144);
    const uint32_t listener_word = frame.Local(kListenerWord[player]);
    const uint32_t pad_word = listener_word + 4;
    *At<u32_be>(listener_word) = player;
    g.CallVirtual(At<void>(input), kManagerAddListenerSlot, listener_word, &mapper->listener);
    *At<u32_be>(pad_word) = player;
    void* pad = At<void>(g.CallVirtual(At<void>(mapper->input), kManagerLogicalPadSlot, pad_word));
    mapper->pad_values = At<game::PadValues>(g.CallVirtual(pad, kPadValuesSlot));
  }
  mapper->bound = 1;
}

// InputClientList::BindAll.
void BindAll(Guest& g, ClientList* list) {
  for (uint32_t i = 0; i < ClientListCount(list, ActionMapper::kClientType, false); i++) {
    ActionMapper* mapper = FindMapper(i);
    const uint32_t input = g.CallVirtual(At<void>(list->owner), kOwnerInputSlot);
    Bind(g, mapper, input);
    ClientListBoundCount(list, ActionMapper::kClientType, true);
  }
}

// ActionMappers::Configure. The index is read back before each call, as the original does.
void Configure(Guest& g, uint32_t index) {
  *At<u32_be>(game::kActionSettingsIndex) = index;
  auto* entries = At<ActionMapperEntry>(game::kActionMappers);
  const auto settings = [] {
    return guest::Element<ActionSettings>(game::kActionSettings,
                                          *At<u32_be>(game::kActionSettingsIndex));
  };
  for (int m = 0; m < game::kMappers; m++) {
    for (uint32_t id = game::kFirstAction; id < game::kFirstAction + kActions; id++) {
      ScalarMode(g);
      const ActionSettings* set = settings();
      g.ctx.f2.f64 = double(float(set->off));
      g.ctx.r7.u64 = set->suppress_ticks;
      g.ctx.f1.f64 = double(float(set->on));
      g.CallVirtual(entries[m].mapper.get(), kSetThresholdSlot, id);
      set = settings();
      g.CallVirtual(entries[m].mapper.get(), kSetRepeatSlot, id, uint32_t(set->repeat_delay),
                    uint32_t(set->repeat_period));
      ScalarMode(g);
      set = settings();
      g.ctx.f3.f64 = double(float(set->curve_maximum));
      g.ctx.f2.f64 = double(float(set->curve_dead_zone));
      g.ctx.f1.f64 = double(float(set->curve_center));
      g.CallVirtual(entries[m].mapper.get(), kSetCurveSlot, id);
    }
  }
}

void* OperatorNew(Guest& g, uint32_t bytes) { return At<void>(g.Call(sub_8258C000, bytes)); }

// ActionMappers::Init
void Init(Guest& g, uint32_t owner, uint32_t index) {
  *At<u32_be>(game::kInputOwner) = owner;
  auto* list = static_cast<ClientList*>(OperatorNew(g, kInputClientListBytes));
  if (list != nullptr) {
    ConstructInputClientList(list, *At<u32_be>(game::kInputOwner));
  }
  *At<u32_be>(game::kInputClients) = AddressOf(list);
  auto* entries = At<ActionMapperEntry>(game::kActionMappers);
  for (uint32_t player = 0; player < uint32_t(game::kMappers); player++) {
    auto* mapper = static_cast<ActionMapper*>(OperatorNew(g, kMapperBytes));
    if (mapper != nullptr) {
      ConstructMapper(g, mapper, player);
    }
    entries[player].mapper = mapper;
  }
  for (int m = 0; m < game::kMappers; m++) {
    ClientListAdd(&entries[m].mapper->client);
  }
  BindAll(g, At<ClientList>(*At<u32_be>(game::kInputClients)));
  Configure(g, index);
}

// --- The update ---

bool ProcessorAllHeld(const InputProcessor* processor, uint32_t mask) {
  return game::InputProcessorAllHeld(processor, mask);
}

// A pad value's size as a raw value, the low 16 bits.
uint16_t RawMagnitude(float value) {
  const float scaled = value * kFullScale;
  return uint16_t(base::TruncateToInt64(std::fabs(double(scaled))));
}

// An axis from its two directions' raw values: 0 to 32,767.
uint16_t RawAxis(uint16_t negative, uint16_t positive) {
  const float down = NegMulSub(RawToFloat(negative), kAxisScale, kHalf);
  const float value = MulAdd(RawToFloat(positive), kAxisScale, down);
  return uint16_t(base::TruncateToInt64(value * kFullScale));
}

// The listener's held-word buttons and their actions.
struct ButtonAction {
  uint32_t mask;
  uint32_t id;
};
constexpr ButtonAction kButtonActions[] = {
    {0x1, 153},     {0x2, 154},     {0x4, 155},      {0x8, 156},       {0x10, 159},
    {0x20, 158},    {0x40, 160},    {0x80, 157},     {0x1000, 161},    {0x10000, 162},
    {0x4000, 165},  {0x40000, 166}, {0x100000, 152}, {0x200000, 151},
};

// The raw actions each direction of the pad's values fills.
enum RawAction : int {
  kValue2 = 12,
  kValue6 = 13,
  kValue1Above = 16,
  kValue1Below = 17,
  kValue0Below = 18,
  kValue0Above = 19,
  kValue5Above = 20,
  kValue5Below = 21,
  kValue4Below = 22,
  kValue4Above = 23,
};

// ActionMapper::Update
void MapperUpdate(Guest& g, ActionMapper* mapper) {
  guest::StackFrame frame(g.ctx, 320);  // ActionMapper::Update's, so Rebuild's and Words' frames sit as they did.
  for (u16_be& raw : mapper->raw) {
    raw = 0;
  }
  ScalarMode(g);
  const auto pad = [&](int value) { return float(mapper->pad_values->values[value]); };
  const auto split = [&](float value, int above, int below) {
    if (value > kZero) {
      mapper->raw[above] = RawMagnitude(value);
    } else if (value < kZero) {
      mapper->raw[below] = RawMagnitude(value);
    }
  };
  split(pad(1), kValue1Above, kValue1Below);
  split(pad(0), kValue0Above, kValue0Below);
  split(pad(5), kValue5Above, kValue5Below);
  split(pad(4), kValue4Above, kValue4Below);
  mapper->raw[kValue2] = RawMagnitude(pad(2));
  mapper->raw[kValue6] = RawMagnitude(pad(6));
  for (const ButtonAction& button : kButtonActions) {
    if (ProcessorAllHeld(&mapper->listener, button.mask)) {
      mapper->raw[IndexOf(button.id)] = kFullRaw;
    }
  }
  ScalarMode(g);
  const auto raw = [&](int action) { return uint16_t(mapper->raw[action]); };
  mapper->raw[24] = RawAxis(raw(4), raw(5));
  mapper->raw[25] = RawAxis(raw(2), raw(3));
  mapper->raw[26] = RawAxis(raw(kValue0Below), raw(kValue0Above));
  mapper->raw[27] = RawAxis(raw(kValue1Above), raw(kValue1Below));
  mapper->raw[28] = RawAxis(raw(kValue4Below), raw(kValue4Above));
  mapper->raw[29] = RawAxis(raw(kValue5Above), raw(kValue5Below));
  Rebuild(g, &mapper->states, &mapper->config, mapper->raw);
}

// ActionMappers::Update. Calls each mapper through its address, which subtick wraps.
uint32_t UpdateAll(Guest& g, ClientList* list) {
  uint32_t count = ClientListBoundCount(list, ActionMapper::kClientType, false);
  for (uint32_t i = 0; i < count; i++) {
    g.Call(sub_8210C4A8, FindMapper(i));  // ActionMapper::Update
    count = ClientListBoundCount(list, ActionMapper::kClientType, false);
  }
  return count;
}

}  // namespace

// ActionMappers::Update (sub_8210B140), from subtick's wrapper.
void hooks::NativeActionMappers_Update(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8210B140(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = UpdateAll(g, At<ClientList>(ctx.r3.u32));
}

// ActionMapper::Update (sub_8210C4A8), from subtick's wrapper.
void hooks::NativeActionMappers_MapperUpdate(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8210C4A8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  MapperUpdate(g, At<ActionMapper>(ctx.r3.u32));
}

#define SBX_ACTION_MAPPERS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                    \
  if (!On()) {                            \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  Guest g(ctx, base);

// --- The input clients ---

namespace game {

// ClientList::Count and BoundCount
uint32_t ClientListCount(ClientList* list, uint32_t type, bool add) {
  if (add) {
    ++list->counts[type];
  }
  return list->counts[type];
}

// ClientList::Find
ClientNode* ClientListFind(uint32_t type, uint32_t n) {
  ClientList* list = GlobalClientList();
  if (list == nullptr) {
    return nullptr;
  }
  for (ClientNode* node = list->first; node != nullptr; node = node->next) {
    if (node->type == type) {
      if (n == 0) {
        return node;
      }
      n--;
    }
  }
  return nullptr;
}

// ActionMappers::Init
void ActionMappersInit(Guest& g, uint32_t owner, uint32_t index) { ::Init(g, owner, index); }

}  // namespace game

// InputClient::InputClient and ClientNode::ClientNode
extern "C" REX_FUNC(sub_8210AF88) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210AF88)
  ConstructInputClient(At<ClientNode>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82581DE0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581DE0)
  ConstructNode(At<ClientNode>(ctx.r3.u32), ctx.r4.u32);
}

// InputClientList::InputClientList
extern "C" REX_FUNC(sub_8210AFD8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210AFD8)
  ConstructInputClientList(At<ClientList>(ctx.r3.u32), ctx.r4.u32);
}

// ClientList::ClientList
extern "C" REX_FUNC(sub_82581ED0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581ED0)
  ConstructList(At<ClientList>(ctx.r3.u32));
}

// InputClientList::Add
extern "C" REX_FUNC(sub_8210B028) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B028)
  ClientNode* node = At<ClientNode>(ctx.r4.u32);
  ClientListAdd(node);
  ctx.r3.u64 = AddressOf(node);
}

// ClientList::Add
extern "C" REX_FUNC(sub_82582078) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82582078)
  ClientListAdd(At<ClientNode>(ctx.r3.u32));  // r3 stays the node.
}

// ClientList::Find
extern "C" REX_FUNC(sub_82581F30) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581F30)
  ctx.r3.u64 = AddressOf(ClientListFind(ctx.r3.u32, ctx.r4.u32));
}

// ClientList::Count and BoundCount
extern "C" REX_FUNC(sub_82581F80) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581F80)
  ctx.r3.u64 = ClientListCount(At<ClientList>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u8 != 0);
}

extern "C" REX_FUNC(sub_82581FB0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581FB0)
  ctx.r3.u64 = ClientListBoundCount(At<ClientList>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u8 != 0);
}

// InputClientList::BindAll
extern "C" REX_FUNC(sub_8210B030) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B030)
  BindAll(g, At<ClientList>(ctx.r3.u32));
  ctx.r3.u64 = 1;
}

// --- The mappers' set-up ---

// ActionMappers::Configure
extern "C" REX_FUNC(sub_8209F360) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8209F360)
  Configure(g, ctx.r3.u32);
}

// ActionMappers::Init
extern "C" REX_FUNC(sub_8209F568) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8209F568)
  Init(g, ctx.r3.u32, ctx.r4.u32);
}

// ActionMapper::ActionMapper
extern "C" REX_FUNC(sub_8210C2B8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C2B8)
  ActionMapper* mapper = At<ActionMapper>(ctx.r3.u32);
  ConstructMapper(g, mapper, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(mapper);
}

// ActionMapper::Bind
extern "C" REX_FUNC(sub_8210B398) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B398)
  Bind(g, At<ActionMapper>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = 1;
}

// ActionMapper::ResetStages
extern "C" REX_FUNC(sub_8210C1B0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C1B0)
  ResetStages(g, At<ActionStates>(ctx.r3.u32));
}

// ActionMapper::InitRepeats, ResetWords, InitCurves and ResetAnalog. r3 is left
// as the last object's call left it.
extern "C" REX_FUNC(sub_8210BC70) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BC70)
  InitRepeats(g, At<ActionStates>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8210B9E0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B9E0)
  ResetWords(g, At<ActionStates>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8210BBE8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BBE8)
  InitCurves(g, At<ActionAnalog>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8210B560) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B560)
  ResetAnalog(g, At<ActionAnalog>(ctx.r3.u32));
}

// --- The update's steps ---

// ActionMapper::IndexOf. Its case 0, sub_8210B29C, is split off by the recompiler.
extern "C" REX_FUNC(sub_8210B268) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B268)
  ctx.r3.u64 = IndexOf(ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8210B29C) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B29C)
  ctx.r3.u64 = 0;
}

// ActionMapper::Rebuild
extern "C" REX_FUNC(sub_8210C218) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C218)
  Rebuild(g, At<ActionStates>(ctx.r3.u32), At<ActionConfig>(ctx.r4.u32), At<u16_be>(ctx.r5.u32));
}

// ActionMapper::Words
extern "C" REX_FUNC(sub_8210BCD8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BCD8)
  Words(g, At<ActionStates>(ctx.r3.u32), At<ActionConfig>(ctx.r4.u32), *At<u32_be>(ctx.r5.u32));
}

// ActionMapper::Analog
extern "C" REX_FUNC(sub_8210B908) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B908)
  Analog(g, At<ActionAnalog>(ctx.r3.u32), At<ActionAnalogConfig>(ctx.r4.u32),
         At<u16_be>(ctx.r5.u32));
}

// ActionMapper::Hysteresis
extern "C" REX_FUNC(sub_8210B850) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B850)
  ScalarMode(g);
  ctx.r3.u64 = Hysteresis(At<ActionStates>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64,
                          At<ActionConfig>(ctx.r6.u32));
}

// ActionMapper::CurveUnsigned and CurveCentered
extern "C" REX_FUNC(sub_8210B5D0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B5D0)
  ctx.f1.f64 = double(CurveUnsigned(g, At<ActionAnalog>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u16));
}

extern "C" REX_FUNC(sub_8210B628) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B628)
  ctx.f1.f64 = double(CurveCentered(g, At<ActionAnalog>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u16));
}

// ActionCurve::Apply, the curves' slot 1
extern "C" REX_FUNC(sub_8210B6F0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B6F0)
  ScalarMode(g);
  ctx.f1.f64 = double(CurveApply(At<ActionCurve>(ctx.r3.u32), ctx.f1.f64));
}

// ActionRepeat::Update, the repeats' slot 1
extern "C" REX_FUNC(sub_8210B6A0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B6A0)
  ctx.r3.u64 = RepeatUpdate(At<ActionRepeat>(ctx.r3.u32), ctx.r4.u8 != 0);
}

// InputProcessor::TestHeld
extern "C" REX_FUNC(sub_82572AA8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82572AA8)
  ctx.r3.u64 = ProcessorAllHeld(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// --- The mappers' slots ---

// ActionMapper::SetThreshold (slot 2), SetRepeat (slot 4) and SetCurve (slot 7)
extern "C" REX_FUNC(sub_8210B7D0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B7D0)
  ctx.r3.u64 = SetThreshold(At<ActionMapper>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64, ctx.f2.f64,
                            ctx.r7.u32);
}

extern "C" REX_FUNC(sub_8210BF28) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BF28)
  ctx.r3.u64 = SetRepeat(At<ActionMapper>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

extern "C" REX_FUNC(sub_8210BF68) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BF68)
  ctx.r3.u64 = SetCurve(At<ActionMapper>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64, ctx.f2.f64,
                        ctx.f3.f64);
}

// ActionMapper::Held (slot 8), Pressed (slot 10) and Fired (slot 12)
extern "C" REX_FUNC(sub_8210BFA8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BFA8)
  ctx.r3.u64 = TestAction(At<ActionMapper>(ctx.r3.u32)->states.held, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8210C078) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C078)
  ctx.r3.u64 = TestAction(At<ActionMapper>(ctx.r3.u32)->states.pressed, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8210C148) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C148)
  ctx.r3.u64 = TestAction(At<ActionMapper>(ctx.r3.u32)->states.fired, ctx.r4.u32);
}

// ActionMapper::HeldBefore and Released: as Held.
extern "C" REX_FUNC(sub_8210C010) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C010)
  ctx.r3.u64 = TestAction(At<ActionMapper>(ctx.r3.u32)->states.held_before, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8210C0E0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210C0E0)
  ctx.r3.u64 = TestAction(At<ActionMapper>(ctx.r3.u32)->states.released, ctx.r4.u32);
}

// ActionMapper::AnalogValue: the action's curved value, 0.0 for an id out
// of range.
extern "C" REX_FUNC(sub_8210BBA0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BBA0)
  const uint32_t action = IndexOf(ctx.r4.u32);
  ctx.f1.f64 = action != kNoAction ? float(At<ActionMapper>(ctx.r3.u32)->states.analog.values[action])
                                   : 0.0f;
}

// ActionMapper::AnalogRaw (slot 14)
extern "C" REX_FUNC(sub_8210BB60) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BB60)
  ctx.r3.u64 = AnalogRaw(At<ActionMapper>(ctx.r3.u32), ctx.r4.u32);
}

// --- Teardown and the remaining slots ---

namespace {

// ClientNode::~ClientNode (sub_82581E00)
void DestroyClientNode(ClientNode* node) { node->vtable = kClientNodeVtable; }

// InputClient::~InputClient (sub_8210AFC8)
void DestroyInputClient(ClientNode* client) {
  client->vtable = kInputClientVtable;
  DestroyClientNode(client);
}

// ClientList::~ClientList (sub_82581F10): the list is no longer the last made.
void DestroyClientList(ClientList* list) {
  list->vtable = kClientListVtable;
  *At<u32_be>(kClientList) = 0;
}

// ActionMapper::~ActionMapper: unbound from the input manager first.
void DestroyActionMapper(Guest& g, ActionMapper* mapper) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so Unbind's frame word sits as it did.
  mapper->client.vtable = kMapperVtable;
  game::ActionMapperUnbind(g, mapper);
  game::InputProcessorDestroy(g, &mapper->listener);
  DestroyInputClient(&mapper->client);
}

using game::memory::DeleteIfFlagged;

// ActionMapper::SetRepeatObject (slot 3) and SetCurveObject (slot 6): the
// action's repeat or curve becomes `object`, or the mapper's own for 0, and
// is reset (its slot 0). Nothing for an action the mapper doesn't have.
void SetRepeatObject(Guest& g, ActionMapper* mapper, uint32_t id, uint32_t object) {
  const uint32_t action = IndexOf(id);
  if (action == kNoAction) {
    return;
  }
  ActionStates* states = &mapper->states;
  if (object == 0) {
    object = AddressOf(&states->repeat_objects[action]);
  }
  states->repeats[action].address = object;
  g.CallVirtual(At<void>(object), 0);
}

void SetCurveObject(Guest& g, ActionMapper* mapper, uint32_t id, uint32_t object) {
  const uint32_t action = IndexOf(id);
  if (action == kNoAction) {
    return;
  }
  ActionAnalog* analog = &mapper->states.analog;
  if (object == 0) {
    object = AddressOf(&analog->curve_objects[action]);
  }
  analog->curves[action].address = object;
  g.CallVirtual(At<void>(object), 0);
}

}  // namespace

extern "C" REX_FUNC(sub_82581E00) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581E00)
  DestroyClientNode(At<ClientNode>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8210AFC8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210AFC8)
  DestroyInputClient(At<ClientNode>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82581F10) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581F10)
  DestroyClientList(At<ClientList>(ctx.r3.u32));
}

// The deleting destructors (slot 0): r4 the flags; return r3.
extern "C" REX_FUNC(sub_8210B1B8) {  // InputClient
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B1B8)
  const uint32_t client = ctx.r3.u32;
  DestroyInputClient(At<ClientNode>(client));
  ctx.r3.u64 = DeleteIfFlagged(g, client, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8210B210) {  // InputClientList
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B210)
  const uint32_t list = ctx.r3.u32;
  At<ClientList>(list)->vtable = kInputClientListVtable;
  DestroyClientList(At<ClientList>(list));
  ctx.r3.u64 = DeleteIfFlagged(g, list, ctx.r4.u32);
}

// ActionMapper::~ActionMapper, and its deleting destructor.
extern "C" REX_FUNC(sub_8210B788) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B788)
  DestroyActionMapper(g, At<ActionMapper>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8210BA40) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BA40)
  const uint32_t mapper = ctx.r3.u32;
  DestroyActionMapper(g, At<ActionMapper>(mapper));
  ctx.r3.u64 = DeleteIfFlagged(g, mapper, ctx.r4.u32);
}

// ActionRepeat::Reset (the repeats' slot 0; other classes share it).
extern "C" REX_FUNC(sub_8210B690) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B690)
  At<ActionRepeat>(ctx.r3.u32)->count = 0;
}

// ActionMapper::Reset (slot 1)
extern "C" REX_FUNC(sub_8210BEF0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BEF0)
  ActionMapper* mapper = At<ActionMapper>(ctx.r3.u32);
  ResetWords(g, &mapper->states);
  ResetAnalog(g, &mapper->states.analog);
}

// ActionMapper::SetRepeatObject (slot 3) and SetCurveObject (slot 6): r4 the
// action's id, r5 the object or 0.
extern "C" REX_FUNC(sub_8210BA90) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BA90)
  SetRepeatObject(g, At<ActionMapper>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_8210BAF8) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210BAF8)
  SetCurveObject(g, At<ActionMapper>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// ActionMapper::RawMaximum (slot 13): 32,767, or 0 for an action the mapper
// doesn't have.
extern "C" REX_FUNC(sub_8210B820) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_8210B820)
  ctx.r3.u64 = IndexOf(ctx.r4.u32) == kNoAction ? 0 : 32767;
}

// --- Client nodes' and lists' virtuals (vtables 0x8206E160 and 0x8206E1A0;
// input clients share slots 5 and 14) ---

namespace {

// A client node's virtuals that slots 5 and 14 call. The meaning of 8 is
// only known as a yes or no.
struct ClientNodeSlots {
  static constexpr uint32_t kActive = 8;
  static constexpr uint32_t kRead = 13;
};

bool ClientActive(Guest& g, void* client) {
  return (g.CallVirtual(client, ClientNodeSlots::kActive) & 0xFF) != 0;
}

}  // namespace

// ClientNode's deleting destructor: r4 the flags.
extern "C" REX_FUNC(sub_82581FE0) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581FE0)
  const uint32_t node = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  *At<u32_be>(node) = kClientNodeVtable;
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, node);  // operator delete
  }
  ctx.r3.u64 = node;
}

// ClientList's deleting destructor: the last list made forgotten. r4 the flags.
extern "C" REX_FUNC(sub_82582028) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82582028)
  const uint32_t list = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  *At<u32_be>(list) = kClientListVtable;
  *At<u32_be>(kClientList) = 0;
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, list);  // operator delete
  }
  ctx.r3.u64 = list;
}

// Slot 5: 1.0 when active, else 0.0.
extern "C" REX_FUNC(sub_82581E88) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581E88)
  ctx.f1.f64 = ClientActive(g, At<void>(ctx.r3.u32)) ? double(kOne) : double(kZero);
}

// Slot 14: slot 13's answer for r4 when active, else 0.
extern "C" REX_FUNC(sub_82581E18) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581E18)
  void* client = At<void>(ctx.r3.u32);
  const uint32_t which = ctx.r4.u32;
  if (ClientActive(g, client)) {
    g.CallVirtual(client, ClientNodeSlots::kRead, which);  // Its r3 is the answer, as it left it.
  } else {
    ctx.r3.u64 = 0;
  }
}

// Slot 13 of a plain client node: -1.
extern "C" REX_FUNC(sub_82581E10) {
  SBX_ACTION_MAPPERS_FALLBACK(sub_82581E10)
  ctx.r3.u64 = ~uint64_t(0);
}
