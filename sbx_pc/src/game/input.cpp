// The input layer (--native_input): the input manager, the physical pads read
// from XInput, the logical pads and the input processors. A listener added to
// a logical pad takes over from the one before it, which is reset.

#include <bit>
#include <cmath>
#include <cstdint>

#include <simde/x86/sse2.h>
#include <simde/x86/sse4.1.h>

#include "base/settings.h"
#include "game/input.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_input, true, "Overrides", "Runtime", "Input manager and controllers.");

namespace {

using game::InputManager;
using game::InputProcessor;
using game::InputSetUp;
using game::LogicalPad;
using game::PadMotor;
using game::PadValues;
using game::PhysicalPad;
using game::PtrList;
using game::PtrListNode;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

constexpr uint32_t kInputManagerVtable = 0x82000F40;
constexpr uint32_t kInputProcessorBaseVtable = 0x820699E0;
constexpr uint32_t kInputProcessorVtable = 0x82068EA4;
constexpr uint32_t kLogicalPadVtable = 0x820699CC;
constexpr uint32_t kPhysicalPadVtable = 0x820699D4;
constexpr uint32_t kFunctorVtable = 0x820028DC;  // Member function handler.
constexpr uint32_t kFunctorBaseVtable = 0x82000AC0;  // Left on a handler once destroyed.

constexpr uint32_t kInputManagerBytes = 3984;

// The handlers the manager registers with the message dispatcher.
constexpr uint32_t kTickMessage = 5;
constexpr uint32_t kMessage7 = 7;
constexpr uint32_t kInputUpdate = 0x82099700;  // Input::Update.
constexpr uint32_t kOnMessage7 = 0x82099210;
constexpr uint32_t kDispatcherAddTickSlot = 2;
constexpr uint32_t kDispatcherAddSlot = 1;

constexpr uint32_t kUpdateSlot = 1;
constexpr uint32_t kValuesSlot = 1;

// Read-only image data.
constexpr float kZero = 0.0f;  // [0x82000A24]
constexpr float kOne = 1.0f;   // [0x82000A20]
constexpr float kButtonThreshold = 0.5f;  // [0x82001BDC]
constexpr float kStickScale = std::bit_cast<float>(0x38000100u);       // [0x82002BB4], 1 / 32,767
constexpr float kStickNegativeScale = std::bit_cast<float>(0xB8000100u);  // [0x820699DC]
constexpr float kTriggerScale = std::bit_cast<float>(0x3B808081u);     // [0x820021C0], 1 / 255
constexpr float kMotorScale = 65535.0f;                                 // [0x820021FC]

// XINPUT_STATE and XINPUT_VIBRATION, on the pad reader's stack.
struct XInputState {
  u32_be packet;
  u16_be buttons;
  uint8_t left_trigger;
  uint8_t right_trigger;
  guest::i16_be thumbs[4];  // Left x, y, right x, y.
};
GUEST_SIZE(XInputState, 16);

struct XInputVibration {
  u16_be motors[2];
};

constexpr uint32_t kXInputFlagGamepad = 1;  // XINPUT_FLAG_GAMEPAD.

// Each button's bit and its pad value, from kFirstButtonValue.
struct ButtonValue {
  uint16_t mask;
  uint32_t value;
};
constexpr ButtonValue kButtonValues[] = {
    {0x0001, 0},  {0x0002, 1},  {0x0004, 2},  {0x0008, 3},  {0x1000, 4},
    {0x2000, 5},  {0x4000, 6},  {0x8000, 7},  {0x0100, 12}, {0x0040, 14},
    {0x0200, 16}, {0x0080, 18}, {0x0010, 20}, {0x0020, 21},
};
constexpr int kFirstButtonValue = 8;

bool On() { return SBX_GET(native_input); }

// The scalar unit doesn't flush to zero, the vector unit does; set as the
// original's float loads and vector steps do.
void ScalarMode(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

class VectorMode {
 public:
  explicit VectorMode(Guest& g) : g_(g) { g_.ctx.fpscr.enableFlushModeUnconditional(); }
  ~VectorMode() { g_.ctx.fpscr.disableFlushModeUnconditional(); }
  VectorMode(const VectorMode&) = delete;
  VectorMode& operator=(const VectorMode&) = delete;

 private:
  Guest& g_;
};

int32_t WrappingAdd(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }

// A float loaded into a register (made a double) and stored back.
float Moved(float x) { return float(double(x)); }

// As fctidz.
int64_t TruncateToInt64(double x) {
  if (std::isnan(x)) {
    return INT64_MIN;
  }
  if (x > double(INT64_MAX)) {
    return INT64_MAX;
  }
  return simde_mm_cvttsd_si64(simde_mm_load_sd(&x));
}

// --- Constructors and the pads' values ---

void ConstructProcessorBase(InputProcessor* processor) {
  processor->vtable = kInputProcessorBaseVtable;
  processor->dead_zones[0] = 0.5f;
  processor->dead_zones[1] = 0.5f;
  processor->dead_zones[2] = 0.0f;
  processor->dead_zones[3] = 0.0f;
  for (Vector& v : processor->sticks) {
    v.w = 1.0f;
  }
  for (Vector& v : processor->normalized) {
    v.w = 1.0f;
  }
  for (Vector& v : processor->directions) {
    v.w = 1.0f;
  }
  processor->pressed = 0;
  processor->released = 0;
  processor->held = 0;
  processor->repeat_delay = 20;
  processor->repeat_period = 4;
  for (guest::i32_be& ticks : processor->held_ticks) {
    ticks = 0;
  }
}

void ConstructProcessor(InputProcessor* processor) {
  ConstructProcessorBase(processor);
  processor->vtable = kInputProcessorVtable;
}

void ConstructLogicalPad(LogicalPad* pad) {
  pad->vtable = kLogicalPadVtable;
  for (game::PadBinding& binding : pad->bindings) {
    binding.enabled = 0;
    binding.unknown_1[0] = 0;
    binding.unknown_1[1] = 0;
    binding.unknown_1[2] = 0;
    binding.pad = 0;
  }
}

void ConstructPhysicalPad(PhysicalPad* pad) {
  pad->vtable = kPhysicalPadVtable;
  pad->flags = 0;
  for (PadMotor& motor : pad->motors) {
    motor.speed = 0.0f;
    motor.held = 0;
    motor.ticks = 0;
  }
}

// --- The input processors ---

// InputProcessor::Assign: all but the vtable.
void ProcessorAssign(Guest& g, InputProcessor* to, const InputProcessor* from) {
  g.ctx.fpscr.disableFlushMode();  // Scalar float moves, as the original.
  for (int i = 0; i < 4; i++) {
    to->dead_zones[i].raw = from->dead_zones[i].raw;
  }
  for (int s = 0; s < 2; s++) {
    to->sticks[s] = from->sticks[s];
    to->normalized[s] = from->normalized[s];
    to->directions[s] = from->directions[s];
  }
  for (int s = 0; s < 2; s++) {
    to->lengths[s] = Moved(from->lengths[s]);
  }
  for (int b = 0; b < InputProcessor::kButtons; b++) {
    to->buttons[b] = Moved(from->buttons[b]);
  }
  to->pressed.raw = from->pressed.raw;
  to->released.raw = from->released.raw;
  to->held.raw = from->held.raw;
  to->repeat_delay.raw = from->repeat_delay.raw;
  to->repeat_period.raw = from->repeat_period.raw;
  for (int b = 0; b < InputProcessor::kButtons; b++) {
    to->held_ticks[b].raw = from->held_ticks[b].raw;
  }
}

// The vector unit's lane order: x in the last lane.
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }

Vector FromLanes(simde__m128 lanes) {
  alignas(16) float f[4];
  simde_mm_store_ps(f, lanes);
  return Vector{f[3], f[2], f[1], f[0]};
}

// As vmsum3fp, the reciprocal square root and one Newton step; a zero vector
// stays zero.
Vector NormalizedDirection(Guest& g, const Vector& v) {
  VectorMode mode(g);
  const simde__m128 a = Lanes(v);
  const simde__m128 half = simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_set1_epi32(1)),
                                           simde_mm_castsi128_ps(simde_mm_set1_epi32(0x3F000000)));
  const simde__m128 dot = simde_mm_dp_ps(a, a, 0xEF);
  simde__m128 estimate = simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(dot));
  const simde__m128 half_dot = simde_mm_mul_ps(dot, half);
  const simde__m128 zero = simde_mm_cmpeq_ps(dot, simde_mm_castsi128_ps(simde_mm_set1_epi32(0)));
  const simde__m128 squared = simde_mm_mul_ps(estimate, estimate);
  const simde__m128 step =
      simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(half_dot, squared), half),
                      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
  estimate = simde_mm_add_ps(simde_mm_mul_ps(estimate, step), estimate);
  const simde__m128 scaled = simde_mm_mul_ps(a, estimate);
  const simde__m128i picked = simde_mm_or_si128(
      simde_mm_andnot_si128(simde_mm_castps_si128(zero), simde_mm_castps_si128(scaled)),
      simde_mm_and_si128(simde_mm_castps_si128(zero), simde_mm_castps_si128(dot)));
  return FromLanes(simde_mm_castsi128_ps(picked));
}

// lvx/stvx use the 16-byte aligned address.
Vector& AlignedVector(Vector& v) { return *At<Vector>(AddressOf(&v) & ~0xFu); }

// InputProcessor::Update
void ProcessorUpdate(Guest& g, InputProcessor* processor, void* pad) {
  const PadValues* values = At<PadValues>(g.CallVirtual(pad, kValuesSlot));
  ScalarMode(g);
  for (int s = 0; s < 2; s++) {
    Vector& stick = processor->sticks[s];
    stick.x = Moved(values->values[4 * s + 0]);
    stick.y = Moved(values->values[4 * s + 1]);
    stick.z = Moved(values->values[4 * s + 2]);
    stick.w = Moved(values->values[4 * s + 3]);
  }
  for (int s = 0; s < 2; s++) {
    // One that crossed zero is 0.
    f32_be* normalized = &processor->normalized[s].x;
    const f32_be* stick = &processor->sticks[s].x;
    for (int k = 0; k < 4; k++) {
      const float value = stick[k];
      const float dead_zone = processor->dead_zones[k];
      if (value > kZero) {
        const float n = (value - dead_zone) / (kOne - dead_zone);
        normalized[k] = n;
        if (n < kZero) {
          normalized[k] = kZero;
        }
      } else {
        const float n = (value + dead_zone) / (kOne - dead_zone);
        normalized[k] = n;
        if (n > kZero) {
          normalized[k] = kZero;
        }
      }
    }
    Vector& direction = processor->directions[s];
    direction.x = Moved(processor->normalized[s].x);
    direction.y = Moved(processor->normalized[s].y);
    direction.z = kZero;
    direction.w = kZero;
    const float x = direction.x;
    const float squares = float(std::fma(double(float(direction.z)), double(float(direction.z)),
                                         double(x * x)));
    const float length_squared =
        float(std::fma(double(float(direction.y)), double(float(direction.y)), double(squares)));
    processor->lengths[s] = float(std::sqrt(double(length_squared)));
    Vector& aligned = AlignedVector(direction);
    aligned = NormalizedDirection(g, aligned);
  }
  const uint32_t held_before = processor->held;
  processor->held = 0;
  for (int b = 0; b < InputProcessor::kButtons; b++) {
    const float value = values->values[kFirstButtonValue + b];
    processor->buttons[b] = Moved(value);
    if (value > kButtonThreshold) {
      processor->held = processor->held | (1u << b);
      const int32_t ticks = WrappingAdd(processor->held_ticks[b], 1);
      processor->held_ticks[b] = ticks;
      if (ticks > WrappingAdd(processor->repeat_period, processor->repeat_delay)) {
        processor->held_ticks[b] = int32_t(processor->repeat_delay);
      }
    } else {
      processor->held_ticks[b] = 0;
    }
  }
  const uint32_t held = processor->held;
  const uint32_t changed = held ^ held_before;
  processor->pressed = held & changed;
  processor->released = changed & held_before;
}

// InputProcessor::PressedOrRepeat: the mask's lowest button only.
bool ProcessorPressedOrRepeat(const InputProcessor* processor, uint32_t mask) {
  int button = 0;
  while (button < InputProcessor::kButtons && (mask & (1u << button)) == 0) {
    button++;
  }
  if (button == InputProcessor::kButtons || (processor->held & (1u << button)) == 0) {
    return false;
  }
  const int32_t ticks = processor->held_ticks[button];
  const int32_t delay = processor->repeat_delay;
  return ticks >= delay ? ticks == delay : ticks == 1;
}

// InputProcessor::Reset: keeps the dead zones, button values and repeat ticks.
void ProcessorReset(InputProcessor* processor) {
  for (int s = 0; s < 2; s++) {
    processor->sticks[s] = Vector{kZero, kZero, kZero, kZero};
    processor->normalized[s] = Vector{kZero, kZero, kZero, kZero};
    processor->directions[s] = Vector{kZero, kZero, kZero, kZero};
    processor->lengths[s] = kZero;
  }
  processor->held = 0;
  processor->pressed = 0;
  processor->released = 0;
  for (guest::i32_be& ticks : processor->held_ticks) {
    ticks = 0;
  }
}

// --- The physical pads ---

// PadMotor::Tick
void PadMotorTick(PadMotor* motor) {
  if (motor->held != 0 || motor->ticks <= 0) {
    return;
  }
  motor->ticks = motor->ticks - 1;
  if (motor->ticks == 0) {
    motor->speed = kZero;
  }
}

// The XamInput calls.
uint32_t XInputGetCapabilities(Guest& g, uint32_t user, uint32_t flags, uint32_t capabilities) {
  return g.Call(__imp__XamInputGetCapabilities, user, flags, capabilities);
}

uint32_t XInputGetState(Guest& g, uint32_t user, uint32_t state) {
  return g.Call(__imp__XamInputGetState, user, 0u, state);
}

uint32_t XInputSetState(Guest& g, uint32_t user, uint32_t vibration) {
  return g.Call(__imp__XamInputSetState, user, 0u, vibration, 0u, 0u, 0u);
}

// PhysicalPad::Read: each stick axis is also split into its two halves.
// Flags 0x2: connected on this read, 0x4: lost on this read.
void PhysicalPadRead(Guest& g, PhysicalPad* pad, uint32_t user) {
  const uint32_t flags_before = pad->flags;
  for (f32_be& value : pad->values.values) {
    value = 0.0f;
  }
  guest::StackFrame frame(g.ctx, 304);
  const uint32_t state_address = frame.Local(80);
  const uint32_t vibration_address = frame.Local(104);
  const bool was_connected = (flags_before & PhysicalPad::kConnected) != 0;
  const uint32_t flags = pad->flags;
  if (XInputGetState(g, user, state_address) != 0) {
    pad->flags = flags & ~PhysicalPad::kConnected;
    if (was_connected) {
      pad->flags = pad->flags | 0x4;
    } else {
      pad->flags = pad->flags & ~0x4u;
    }
    return;
  }
  pad->flags = flags | PhysicalPad::kConnected;
  if (was_connected) {
    pad->flags = pad->flags & ~0x2u;
  } else {
    pad->flags = pad->flags | 0x2;
    XInputGetCapabilities(g, user, kXInputFlagGamepad, AddressOf(&pad->capabilities));
  }
  PadMotorTick(&pad->motors[0]);
  PadMotorTick(&pad->motors[1]);
  auto* vibration = At<XInputVibration>(vibration_address);
  ScalarMode(g);
  for (int m = 0; m < 2; m++) {
    const float speed = pad->motors[m].speed * kMotorScale;  // PadMotor::Speed
    vibration->motors[m] = uint16_t(TruncateToInt64(speed));
  }
  XInputSetState(g, user, vibration_address);
  ScalarMode(g);
  const XInputState* state = At<XInputState>(state_address);
  f32_be* values = pad->values.values;
  for (const ButtonValue& button : kButtonValues) {
    if ((state->buttons & button.mask) != 0) {
      values[kFirstButtonValue + button.value] = kOne;
    }
  }
  const auto axis = [](int16_t v) { return float(double(int64_t(v))); };
  const float left_x = axis(state->thumbs[0]);
  const float left_y = axis(state->thumbs[1]);
  const float right_x = axis(state->thumbs[2]);
  const float right_y = axis(state->thumbs[3]);
  const float left_trigger = float(double(int64_t(state->left_trigger))) * kTriggerScale;
  const float right_trigger = float(double(int64_t(state->right_trigger))) * kTriggerScale;
  values[3] = kZero;
  values[7] = kZero;
  values[21] = left_trigger;
  values[25] = right_trigger;
  const float up = left_y * kStickScale;
  const float right_up = right_y * kStickScale;
  const float right = right_x * kStickScale;
  const float across = left_x * kStickScale;
  values[5] = right_up;
  values[4] = right;
  values[2] = left_trigger;
  values[6] = right_trigger;
  const float down = left_y * kStickNegativeScale;
  const float back = left_x * kStickNegativeScale;
  values[32] = up;
  values[34] = across;
  values[33] = down;
  values[35] = back;
  values[36] = up;
  values[37] = down;
  values[38] = across;
  values[39] = back;
  values[0] = across;
  values[1] = up;
}

// --- The logical pads ---

// LogicalPad::Bind
void LogicalPadBind(LogicalPad* pad, uint32_t index, uint32_t source) {
  game::PadBinding* binding = Element<game::PadBinding>(AddressOf(pad->bindings), index);
  binding->enabled = 1;
  binding->pad = source;
}

// LogicalPad::Build: the sum of its bound pads' values, clamped.
void LogicalPadBuild(Guest& g, LogicalPad* pad) {
  constexpr float kLeast = -1.0f;  // [0x82001BD8]
  constexpr int kAxes = 8;
  f32_be* values = pad->values.values;
  for (int k = 0; k < PadValues::kCount; k++) {
    values[k] = kZero;
  }
  for (const game::PadBinding& binding : pad->bindings) {
    if (binding.enabled == 0 || binding.pad == 0) {
      continue;
    }
    const PadValues* source = At<PadValues>(g.CallVirtual(At<void>(binding.pad), kValuesSlot));
    ScalarMode(g);
    for (int k = 0; k < PadValues::kCount; k++) {
      values[k] = source->values[k] + values[k];
    }
  }
  ScalarMode(g);
  for (int k = 0; k < kAxes; k++) {
    const float value = values[k];
    if (value > kOne) {
      values[k] = kOne;
    } else if (value < kLeast) {
      values[k] = kLeast;
    }
  }
  for (int k = kAxes; k < PadValues::kCount; k++) {
    if (values[k] > kOne) {
      values[k] = kOne;
    }
  }
}

// --- The input manager ---

// Input::Update
void InputUpdate(Guest& g, InputManager* manager) {
  for (uint32_t i = 0; i < uint32_t(InputManager::kPhysicalPads); i++) {
    PhysicalPadRead(g, &manager->physical_pads[i], i);
  }
  for (LogicalPad& pad : manager->logical_pads) {
    LogicalPadBuild(g, &pad);
  }
  for (int j = 0; j < InputManager::kLogicalPads; j++) {
    g.CallVirtual(&manager->processors[j], kUpdateSlot, &manager->logical_pads[j]);
  }
  for (int j = 0; j < InputManager::kLogicalPads; j++) {
    PtrList& listeners = manager->listeners[j];
    if (listeners.size != 0) {
      const PtrListNode* last = listeners.head->previous;
      g.CallVirtual(At<void>(last->value), kUpdateSlot, &manager->logical_pads[j]);
    }
  }
}

// InputManager::InputManager
void ConstructManager(Guest& g, InputManager* manager, const InputSetUp* setup) {
  manager->vtable = kInputManagerVtable;
  for (LogicalPad& pad : manager->logical_pads) {
    ConstructLogicalPad(&pad);
  }
  for (PhysicalPad& pad : manager->physical_pads) {
    ConstructPhysicalPad(&pad);
  }
  for (InputProcessor& processor : manager->processors) {
    ConstructProcessor(&processor);
  }
  for (PtrList& list : manager->listeners) {
    g.Call(sub_82099420, &list);  // PtrList::PtrList
  }
  // The dispatcher takes the message id and the handler by address.
  guest::StackFrame frame(g.ctx, 192);
  auto* id = At<u32_be>(frame.Local(80));
  auto* tick = At<game::MessageFunctor>(frame.Local(88));
  auto* message7 = At<game::MessageFunctor>(frame.Local(104));
  manager->unknown_4 = setup->unknown_4;
  *tick = {kFunctorVtable, AddressOf(manager), kInputUpdate};
  *id = kTickMessage;
  g.CallVirtual(At<void>(setup->dispatcher), kDispatcherAddTickSlot, id, tick);
  tick->vtable = kFunctorBaseVtable;
  *message7 = {kFunctorVtable, AddressOf(manager), kOnMessage7};
  *id = kMessage7;
  g.CallVirtual(At<void>(setup->dispatcher), kDispatcherAddSlot, id, message7);
  message7->vtable = kFunctorBaseVtable;
  for (int i = 0; i < InputManager::kPhysicalPads; i++) {
    LogicalPadBind(&manager->logical_pads[i], 0, AddressOf(&manager->physical_pads[i]));
  }
  for (uint32_t i = 0; i < 4; i++) {
    LogicalPadBind(&manager->logical_pads[InputManager::kAnyPad], i, AddressOf(&manager->logical_pads[i]));
  }
}

// InputManager::AddListener (slot 3): the new listener starts from the pad's
// processor.
void AddListener(Guest& g, InputManager* manager, uint32_t pad, InputProcessor* listener) {
  PtrList* list = Element<PtrList>(AddressOf(manager->listeners), pad);
  if (list->size != 0) {
    ProcessorReset(At<InputProcessor>(list->head->previous->value));
  }
  game::PtrListInsert(g, list, list->head, AddressOf(listener));
  ProcessorAssign(g, listener, Element<InputProcessor>(AddressOf(manager->processors), pad));
}

// InputManager::RemoveListener (slot 4): the new last listener starts from
// the pad's processor again.
void RemoveListener(Guest& g, InputManager* manager, uint32_t pad, InputProcessor* listener) {
  ProcessorReset(listener);
  PtrList* list = Element<PtrList>(AddressOf(manager->listeners), pad);
  const u32_be removed = AddressOf(listener);
  game::PtrListRemove(g, list, &removed);
  if (list->size != 0) {
    ProcessorAssign(g, At<InputProcessor>(list->head->previous->value),
                    Element<InputProcessor>(AddressOf(manager->processors), pad));
  }
}

// Input::Create
InputManager* CreateManager(Guest& g, const InputSetUp* setup) {
  auto* manager = At<InputManager>(g.Call(sub_8258C000, kInputManagerBytes));  // operator new
  if (manager != nullptr) {
    ConstructManager(g, manager, setup);
  }
  return manager;
}

}  // namespace

bool game::InputProcessorAllHeld(const InputProcessor* processor, uint32_t mask) {
  return (processor->held & mask) == mask;
}

bool game::InputProcessorAnyPressed(const InputProcessor* processor, uint32_t mask) {
  return (processor->pressed & mask) != 0;
}

// Input::Update (sub_82099700), from subtick's wrapper: r3 the manager.
void hooks::NativeInput_Update(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_82099700(ctx, base);
    return;
  }
  Guest g(ctx, base);
  InputUpdate(g, At<InputManager>(ctx.r3.u32));
}

#define SBX_INPUT_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();             \
  if (!On()) {                     \
    __imp__##name(ctx, base);      \
    return;                        \
  }                                \
  Guest g(ctx, base);

// --- Constructors and the pads' values ---

// InputProcessor::InputProcessor
extern "C" REX_FUNC(sub_825729F8) {
  SBX_INPUT_FALLBACK(sub_825729F8)
  InputProcessor* processor = At<InputProcessor>(ctx.r3.u32);
  ConstructProcessor(processor);
  ctx.r3.u64 = AddressOf(processor);
}

// InputProcessorBase::InputProcessorBase
extern "C" REX_FUNC(sub_82577950) {
  SBX_INPUT_FALLBACK(sub_82577950)
  ConstructProcessorBase(At<InputProcessor>(ctx.r3.u32));
}

// LogicalPad::LogicalPad
extern "C" REX_FUNC(sub_82577370) {
  SBX_INPUT_FALLBACK(sub_82577370)
  ConstructLogicalPad(At<LogicalPad>(ctx.r3.u32));
}

// PhysicalPad::PhysicalPad
extern "C" REX_FUNC(sub_825773E8) {
  SBX_INPUT_FALLBACK(sub_825773E8)
  ConstructPhysicalPad(At<PhysicalPad>(ctx.r3.u32));
}

// LogicalPad::Values and PhysicalPad::Values
extern "C" REX_FUNC(sub_82577368) {
  SBX_INPUT_FALLBACK(sub_82577368)
  ctx.r3.u64 = AddressOf(&At<LogicalPad>(ctx.r3.u32)->values);
}

extern "C" REX_FUNC(sub_82582398) {
  SBX_INPUT_FALLBACK(sub_82582398)
  ctx.r3.u64 = AddressOf(&At<PhysicalPad>(ctx.r3.u32)->values);
}

// PhysicalPad::Flags: r3 the result, r4 the pad.
extern "C" REX_FUNC(sub_82577488) {
  SBX_INPUT_FALLBACK(sub_82577488)
  *At<u32_be>(ctx.r3.u32) = At<PhysicalPad>(ctx.r4.u32)->flags;
}

// --- The input manager ---

// InputManager::GetProcessor, GetLogicalPad and GetPhysicalPad (slots 1,
// 2 and 5): r3 the manager, r4 an index's address.
extern "C" REX_FUNC(sub_820991E0) {
  SBX_INPUT_FALLBACK(sub_820991E0)
  ctx.r3.u64 = AddressOf(&At<InputManager>(ctx.r3.u32)->processors[*At<u32_be>(ctx.r4.u32)]);
}

extern "C" REX_FUNC(sub_820991F8) {
  SBX_INPUT_FALLBACK(sub_820991F8)
  ctx.r3.u64 = AddressOf(&At<InputManager>(ctx.r3.u32)->logical_pads[*At<u32_be>(ctx.r4.u32)]);
}

extern "C" REX_FUNC(sub_82099530) {
  SBX_INPUT_FALLBACK(sub_82099530)
  ctx.r3.u64 = AddressOf(&At<InputManager>(ctx.r3.u32)->physical_pads[*At<u32_be>(ctx.r4.u32)]);
}

// InputManager::InputManager: r4 the set-up's block.
extern "C" REX_FUNC(sub_820997F0) {
  SBX_INPUT_FALLBACK(sub_820997F0)
  InputManager* manager = At<InputManager>(ctx.r3.u32);
  ConstructManager(g, manager, At<InputSetUp>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(manager);
}

// Input::Create: r3 the set-up's block.
extern "C" REX_FUNC(sub_820999F8) {
  SBX_INPUT_FALLBACK(sub_820999F8)
  ctx.r3.u64 = AddressOf(CreateManager(g, At<InputSetUp>(ctx.r3.u32)));
}

// --- The input processors ---

// InputProcessor::Assign: r4 the source.
extern "C" REX_FUNC(sub_82099288) {
  SBX_INPUT_FALLBACK(sub_82099288)
  ProcessorAssign(g, At<InputProcessor>(ctx.r3.u32), At<InputProcessor>(ctx.r4.u32));
}

// InputProcessor::Update (slot 1): r4 the logical pad.
extern "C" REX_FUNC(sub_82577A08) {
  SBX_INPUT_FALLBACK(sub_82577A08)
  ProcessorUpdate(g, At<InputProcessor>(ctx.r3.u32), At<void>(ctx.r4.u32));
}

// InputProcessor::TestPressed, TestRepeat and PressedOrRepeat: r4 the mask's
// address.
extern "C" REX_FUNC(sub_82572A48) {
  SBX_INPUT_FALLBACK(sub_82572A48)
  ctx.r3.u64 = game::InputProcessorAnyPressed(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82572A78) {
  SBX_INPUT_FALLBACK(sub_82572A78)
  ctx.r3.u64 = ProcessorPressedOrRepeat(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82577DA0) {
  SBX_INPUT_FALLBACK(sub_82577DA0)
  ctx.r3.u64 = ProcessorPressedOrRepeat(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// InputProcessor::AllHeld and AnyPressed: r4 the mask's address.
extern "C" REX_FUNC(sub_82577D60) {
  SBX_INPUT_FALLBACK(sub_82577D60)
  ctx.r3.u64 = game::InputProcessorAllHeld(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82577D80) {
  SBX_INPUT_FALLBACK(sub_82577D80)
  ctx.r3.u64 = game::InputProcessorAnyPressed(At<InputProcessor>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// InputProcessor::Reset
extern "C" REX_FUNC(sub_82577C80) {
  SBX_INPUT_FALLBACK(sub_82577C80)
  ProcessorReset(At<InputProcessor>(ctx.r3.u32));
}

// InputManager::RemoveListener (slot 4): r4 the logical pad's address, r5
// the processor.
extern "C" REX_FUNC(sub_82099658) {
  SBX_INPUT_FALLBACK(sub_82099658)
  RemoveListener(g, At<InputManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32), At<InputProcessor>(ctx.r5.u32));
}

// InputManager::AddListener (slot 3): r4 the logical pad index's address, r5
// the listener. Returns the listener, as the original leaves r3.
extern "C" REX_FUNC(sub_82099B58) {
  SBX_INPUT_FALLBACK(sub_82099B58)
  InputProcessor* listener = At<InputProcessor>(ctx.r5.u32);
  AddListener(g, At<InputManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32), listener);
  ctx.r3.u64 = AddressOf(listener);
}

// --- The logical pads ---

// LogicalPad::Bind: r4 the binding index's address, r5 the bound pad.
extern "C" REX_FUNC(sub_82577128) {
  SBX_INPUT_FALLBACK(sub_82577128)
  LogicalPadBind(At<LogicalPad>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32), ctx.r5.u32);
}

// LogicalPad::Build: also called from subtick's render pass refresh.
extern "C" REX_FUNC(sub_82577150) {
  SBX_INPUT_FALLBACK(sub_82577150)
  LogicalPadBuild(g, At<LogicalPad>(ctx.r3.u32));
}

// --- The physical pads ---

// PadMotor::Tick and PadMotor::Speed (returns f1).
extern "C" REX_FUNC(sub_82586FE8) {
  SBX_INPUT_FALLBACK(sub_82586FE8)
  PadMotorTick(At<PadMotor>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82586FE0) {
  SBX_INPUT_FALLBACK(sub_82586FE0)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(float(At<PadMotor>(ctx.r3.u32)->speed));
}

// PhysicalPad::Read: r4 the user index's address.
extern "C" REX_FUNC(sub_82577498) {
  SBX_INPUT_FALLBACK(sub_82577498)
  PhysicalPadRead(g, At<PhysicalPad>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// XInputGetCapabilities, XInputGetState and XInputSetState: r3 the user index.
extern "C" REX_FUNC(sub_8259FBF0) {
  SBX_INPUT_FALLBACK(sub_8259FBF0)
  XInputGetCapabilities(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_8259FBF8) {
  SBX_INPUT_FALLBACK(sub_8259FBF8)
  XInputGetState(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8259FC08) {
  SBX_INPUT_FALLBACK(sub_8259FC08)
  XInputSetState(g, ctx.r3.u32, ctx.r4.u32);
}
