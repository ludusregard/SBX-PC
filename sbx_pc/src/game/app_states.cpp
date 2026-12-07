// Native app update and state stack (--native_app_states): App::Update, the
// app's requests, and AppStates (a tree of state layers).
//
// The std::for_each functors are called by guest address, as the game calls
// them. Still recompiled: pop and replace (never seen in play) and the step
// and teardown walks.

#include "base/settings.h"
#include "game/app.h"
#include "game/game_modes.h"

SBX_SETTING_BOOL(native_app_states, true, "Overrides", "Runtime", "App update and state stack.");

namespace {

using game::PtrList;
using game::PtrListNode;
using game::app::App;
using game::app::AppInterfaceSlot;
using game::app::AppMessage;
using game::app::AppStates;
using game::app::Delegate;
using game::app::HandlerMap;
using game::app::HandlerMapIterator;
using game::app::HandlerNode;
using game::app::MemberFunctor;
using game::app::OpList;
using game::app::OpNode;
using game::app::Request;
using game::app::StateLayer;
using game::app::StateOp;
using game::app::StateSlot;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_app_states); }

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return g.Call(sub_8258C000, bytes); }

void CallState(Guest& g, uint32_t state, uint32_t slot, StateLayer* layer) {
  g.CallVirtual(At<void>(state), slot, layer);
}

uint32_t AsState(StateLayer* layer) { return AddressOf(&layer->state_vtable); }

// The stack mustn't be empty.
uint32_t TopState(StateLayer* layer) { return layer->states.head->next->value; }

// The operation queue (std::list<StateOp>)

// OpList::AllocateNodes
OpNode* AllocateOpNodes(Guest& g, uint32_t count) {
  return At<OpNode>(OperatorNew(g, count * uint32_t(sizeof(OpNode))));
}

bool AllocationFits(uint32_t count, uint32_t bytes) {
  return count == 0 || 0xFFFFFFFFu / count >= bytes;
}

// OpList::BuyNode
OpNode* BuyOpNode(Guest& g, OpNode* next, OpNode* previous, const StateOp& op) {
  OpNode* node = AllocateOpNodes(g, 1);
  if (node != nullptr) {
    node->next = next;
    node->previous = previous;
    node->op = op;
  }
  return node;
}

// OpList::OpList
void ConstructOpList(Guest& g, OpList* list) {
  OpNode* head = AllocateOpNodes(g, 1);
  if (head != nullptr) {
    head->next = head;
    head->previous = head;
  }
  list->head = head;
  list->size = 0;
}

// List::Clear
void ClearOpList(Guest& g, OpList* list) {
  OpNode* node = list->head->next;
  list->head->next = list->head;
  list->head->previous = list->head;
  list->size = 0;
  while (node != list->head.get()) {
    OpNode* next = node->next;
    g.Call(sub_8258C868, node);  // operator delete
    node = next;
  }
}

// The state layers

// StateLayer::StateLayer
void ConstructStateLayer(Guest& g, StateLayer* layer, uint32_t owner) {
  layer->vtable = StateLayer::kVtable;
  layer->state_vtable = StateLayer::kStateVtable;
  layer->owner = owner;
  g.Call(sub_82099420, &layer->children);  // PtrList::PtrList
  g.Call(sub_82099420, &layer->states);
  ConstructOpList(g, &layer->ops);
}

// StateLayer::Push (slot 3): queued.
void PushState(Guest& g, StateLayer* layer, uint32_t state) {
  OpList* ops = &layer->ops;
  OpNode* head = ops->head;
  StateOp op;
  op.type = StateOp::kPush;
  op.state = state;
  OpNode* node = BuyOpNode(g, head, head->previous, op);
  ops->size += 1;  // OpList::IncSize (the adapter leaves a queue too long to the original)
  head->previous = node;
  node->previous->next = node;
}

// StateLayer::StateLayer(state)
void ConstructStateLayerWith(Guest& g, StateLayer* layer, uint32_t owner, uint32_t state) {
  ConstructStateLayer(g, layer, owner);
  PushState(g, layer, state);
}

// PtrList::ForEach over a layer's children (child in r4).
void ForEachChild(Guest& g, StateLayer* layer, uint32_t functor) {
  PtrListNode* head = layer->children.head;
  for (PtrListNode* node = head->next; node != head; node = node->next) {
    g.CallAddress(functor, layer, uint32_t(node->value));
  }
}

constexpr uint32_t kToggleOnChild = 0x820ACC90;
constexpr uint32_t kToggleOffChild = 0x820ACCB8;
constexpr uint32_t kUpdateChild = 0x820ACCD8;
constexpr uint32_t kUpdateToggledChild = 0x820ACD40;
constexpr uint32_t kApplyOp = 0x820ADAE8;

// StateLayer::OnToggleOn and OnToggleOff
void ToggleLayer(Guest& g, StateLayer* layer, uint32_t slot, uint32_t child_functor) {
  if (layer->states.size != 0) {
    CallState(g, TopState(layer), slot, layer);
  }
  ForEachChild(g, layer, child_functor);
}

// The toggle-off functor.
void ToggleOffChild(Guest& g, StateLayer* layer, StateLayer* child) {
  CallState(g, AsState(child), StateSlot::kToggleOff, layer);
}

// The update functors.
void UpdateChild(Guest& g, StateLayer* layer, StateLayer* child, uint32_t slot) {
  CallState(g, AsState(child), slot, layer);
  CallState(g, AsState(child), StateSlot::kTick, layer);
}

bool IsLayerEmpty(StateLayer* layer) {
  return layer->states.size == 0 && layer->children.size == 0;
}

// StateLayer::AddChild: returns what PtrList::Insert leaves in r3.
uint32_t AddChild(Guest& g, StateLayer* layer, uint32_t child) {
  CallState(g, child + 4, StateSlot::kOnEnter, layer);
  guest::StackFrame frame(g.ctx, 112);
  *At<u32_be>(frame.Local(80)) = child;
  PtrList* children = &layer->children;
  const uint64_t end = uint64_t(AddressOf(children)) << 32 | children->head.address;
  return g.Call(sub_82099AE0, children, end, frame.Local(80));  // PtrList::Insert
}

// Pop and replace go to the recompiled sub_820ADAE8.
void ApplyOp(Guest& g, StateLayer* layer, const StateOp& op) {
  switch (op.type) {
    case StateOp::kAddLayer: {
      StateLayer* child = At<StateLayer>(OperatorNew(g, sizeof(StateLayer)));
      if (child != nullptr) {
        ConstructStateLayerWith(g, child, layer->owner, op.state);
      }
      AddChild(g, layer, AddressOf(child));
      break;
    }
    case StateOp::kPush: {
      if (layer->states.size != 0) {
        CallState(g, TopState(layer), StateSlot::kOnCovered, layer);
      }
      guest::StackFrame frame(g.ctx, 128);
      *At<u32_be>(frame.Local(80)) = op.state;
      PtrList* states = &layer->states;
      const uint64_t front = uint64_t(AddressOf(states)) << 32 | states->head->next.address;
      g.Call(sub_82099AE0, states, front, frame.Local(80));  // PtrList::Insert
      CallState(g, op.state, StateSlot::kOnEnter, layer);
      break;
    }
    case StateOp::kPop:
    case StateOp::kReplace: {
      const uint64_t word = uint64_t(op.type) << 32 | op.state;
      g.Call(__imp__sub_820ADAE8, layer, word);
      break;
    }
    default:
      break;
  }
}

// StateLayer::ApplyOps
void ApplyOps(Guest& g, StateLayer* layer) {
  OpNode* head = layer->ops.head;
  for (OpNode* node = head->next; node != head; node = node->next) {
    const uint64_t word = uint64_t(node->op.type) << 32 | node->op.state;
    g.CallAddress(kApplyOp, layer, word);
  }
  ClearOpList(g, &layer->ops);
}

// StateLayer::Update and UpdateToggled
void UpdateLayer(Guest& g, StateLayer* layer, uint32_t slot, uint32_t child_functor) {
  if (layer->states.size != 0) {
    CallState(g, TopState(layer), slot, layer);
    CallState(g, TopState(layer), StateSlot::kTick, layer);
  }
  ForEachChild(g, layer, child_functor);
  ApplyOps(g, layer);
}

// The state stack

constexpr uint32_t kAppOwnerSlot = 2;      // The app object's: a layer's owner.
constexpr uint32_t kAppInterfaceSlot = 1;  // And its interface.

// AppStates::AddLayer (slot 1)
uint32_t AddLayer(Guest& g, AppStates* states, uint32_t state) {
  StateLayer* layer = At<StateLayer>(OperatorNew(g, sizeof(StateLayer)));
  if (layer != nullptr) {
    const uint32_t owner = g.CallVirtual(At<void>(states->app), kAppOwnerSlot);
    ConstructStateLayerWith(g, layer, owner, state);
  }
  return AddChild(g, states->root, AddressOf(layer));
}

// AppStates::OnMessage (listener 9)
void OnMessage(Guest& g, AppStates* states, uint32_t interface, uint32_t message) {
  StateLayer* root = states->root;
  switch (message) {
    case AppMessage::kToggleOn:
      ToggleLayer(g, root, StateSlot::kToggleOn, kToggleOnChild);
      break;
    case AppMessage::kStep:
      g.Call(sub_820AD438, root);  // StateLayer::OnStep
      break;
    case AppMessage::kToggleOff:
      ToggleLayer(g, root, StateSlot::kToggleOff, kToggleOffChild);
      break;
    case AppMessage::kTearDown:
      g.Call(sub_820AD758, root);  // StateLayer::TearDown
      break;
    case AppMessage::kShutDown: {
      g.Call(sub_820AD758, root);
      guest::StackFrame frame(g.ctx, 112);
      u32_be* keys = At<u32_be>(frame.Local(80));
      void* app = At<void>(interface);
      keys[0] = 8;
      g.CallVirtual(app, AppInterfaceSlot::kRemoveHandler, &keys[0]);
      keys[1] = 2;
      g.CallVirtual(app, AppInterfaceSlot::kRemoveToggledHandler, &keys[1]);
      keys[2] = 9;
      g.CallVirtual(app, AppInterfaceSlot::kRemoveListener, &keys[2]);
      break;
    }
    default:
      break;
  }
}

// Delegate::Clone (slot 2)
uint32_t CloneDelegate(Guest& g, Delegate* delegate) {
  Delegate* copy = At<Delegate>(OperatorNew(g, sizeof(Delegate)));
  if (copy == nullptr) {
    return 0;
  }
  copy->vtable = Delegate::kVtable;
  copy->object = delegate->object;
  copy->function = delegate->function;
  return AddressOf(copy);
}

constexpr uint32_t kStatesOnUpdate = 0x820AE040;
constexpr uint32_t kStatesOnUpdateToggled = 0x820AE048;
constexpr uint32_t kStatesOnMessage = 0x820AE050;

// AppStates::AppStates. The delegates live on the stack; the app copies
// them, then each gets its base vtable back as its destructor would.
void ConstructAppStates(Guest& g, AppStates* states, const u32_be* set_up) {
  states->vtable = AppStates::kVtable;
  states->app = set_up[0];
  StateLayer* root = At<StateLayer>(OperatorNew(g, sizeof(StateLayer)));
  if (root != nullptr) {
    const uint32_t owner = g.CallVirtual(At<void>(states->app), kAppOwnerSlot);
    ConstructStateLayer(g, root, owner);
  }
  states->root = root;
  void* interface = At<void>(g.CallVirtual(At<void>(states->app), kAppInterfaceSlot));

  guest::StackFrame frame(g.ctx, 176);
  u32_be* key = At<u32_be>(frame.Local(80));
  Delegate* on_update = At<Delegate>(frame.Local(88));
  Delegate* on_update_toggled = At<Delegate>(frame.Local(104));
  Delegate* on_message = At<Delegate>(frame.Local(120));

  *on_update = {Delegate::kVtable, AddressOf(states), kStatesOnUpdate};
  *key = 8;
  g.CallVirtual(interface, AppInterfaceSlot::kAddHandler, key, on_update);
  *on_update_toggled = {Delegate::kVtable, AddressOf(states), kStatesOnUpdateToggled};
  *key = 2;
  on_update->vtable = Delegate::kBaseVtable;
  g.CallVirtual(interface, AppInterfaceSlot::kAddToggledHandler, key, on_update_toggled);
  on_update_toggled->vtable = Delegate::kBaseVtable;
  *on_message = {Delegate::kVtable, AddressOf(states), kStatesOnMessage};
  *key = 9;
  g.CallVirtual(interface, AppInterfaceSlot::kAddListener, key, on_message);
}

}  // namespace

// AppStates::Create: set_up +0 the app object.
uint32_t game::app::CreateAppStates(Guest& g, uint32_t set_up) {
  AppStates* states = At<AppStates>(OperatorNew(g, sizeof(AppStates)));
  if (states == nullptr) {
    return 0;
  }
  ConstructAppStates(g, states, At<u32_be>(set_up));
  return AddressOf(states);
}

namespace {

using game::app::CreateAppStates;

// The app

constexpr uint32_t kRunHandler = 0x82093848;
constexpr uint32_t kRunListener = 0x82093890;
constexpr uint32_t kDeliverMessage = 0x82093BC8;
constexpr uint32_t kApplyRequest = 0x820941F8;

constexpr uint32_t kStartButton = 0x00100000;
constexpr uint32_t kBackButton = 0x00200000;

MemberFunctor AppFunctor(App* app, uint32_t function) {
  MemberFunctor functor{};
  functor.function = function;
  functor.object = 0;
  functor.adjustment = AddressOf(app);
  return functor;
}

void RunHandlers(Guest& g, HandlerMap* map, const MemberFunctor& functor) {
  HandlerMapIterator first;
  first.map = map;
  first.node = map->head->left;
  game::app::HandlerMapForEach(g, first, map->head, functor);
}

// App::RunHandler and RunListener (the maps' functors).
uint32_t InterfaceOrNull(uint32_t app) { return app != 0 ? app + App::kInterfaceOffset : 0; }

void RunHandler(Guest& g, uint32_t app, uint32_t delegate) {
  g.CallVirtual(At<void>(delegate), Delegate::kInvokeSlot, InterfaceOrNull(app));
}

void RunListener(Guest& g, uint32_t app, uint32_t delegate) {
  g.CallVirtual(At<void>(delegate), Delegate::kInvokeSlot, InterfaceOrNull(app),
                app + uint32_t(offsetof(App, message)));
}

// App::DeliverMessage (the messages' functor)
void DeliverMessage(Guest& g, App* app, uint32_t message) {
  app->message = message;
  RunHandlers(g, &app->listeners, AppFunctor(app, kRunListener));
}

// App::ApplyRequest (the requests' functor): even types add, odd remove.
void ApplyRequest(Guest& g, App* app, uint32_t type, uint32_t key, uint32_t delegate) {
  if (type > 7) {
    return;
  }
  HandlerMap* maps[4] = {&app->handlers, &app->toggled_handlers, &app->always_handlers,
                         &app->listeners};
  HandlerMap* map = maps[type / 2];
  if (type % 2 == 0) {
    game::app::HandlerMapInsert(g, map, key, delegate);
  } else {
    game::app::HandlerMapRemove(g, map, key);
  }
}

// App::Update (tick handler 8): player 1's Start toggles the app, and Back
// while toggled runs one step.
void UpdateApp(Guest& g, App* app) {
  constexpr uint32_t kInputManagerSlot = 1;
  constexpr uint32_t kProcessorSlot = 1;
  guest::StackFrame frame(g.ctx, 144);
  u32_be* player = At<u32_be>(frame.Local(80));
  u32_be* word = At<u32_be>(frame.Local(96));
  *player = 0;
  const uint32_t manager = g.CallVirtual(At<void>(app->framework_input), kInputManagerSlot);
  const uint32_t processor = g.CallVirtual(At<void>(manager), kProcessorSlot, player);
  void* interface = At<void>(app->Interface());

  *word = kStartButton;
  if (app->toggled) {
    if ((g.Call(sub_82572A48, processor, word) & 0xFF) != 0) {  // Pressed
      *word = AppMessage::kToggleOff;
      g.CallVirtual(interface, AppInterfaceSlot::kSendMessage, word);
      app->toggled = 0;
    }
    *word = kBackButton;
    if ((g.Call(sub_82572A78, processor, word) & 0xFF) != 0) {  // Pressed or repeating
      *word = AppMessage::kStep;
      g.CallVirtual(interface, AppInterfaceSlot::kSendMessage, word);
      app->step = 1;
    }
  } else if ((g.Call(sub_82572A48, processor, word) & 0xFF) != 0) {
    *word = AppMessage::kToggleOn;
    g.CallVirtual(interface, AppInterfaceSlot::kSendMessage, word);
    app->toggled = 1;
  }

  const MemberFunctor run = AppFunctor(app, kRunHandler);
  if (app->toggled && !app->step) {
    RunHandlers(g, &app->toggled_handlers, run);
  } else {
    RunHandlers(g, &app->handlers, run);
    app->step = 0;
  }
  RunHandlers(g, &app->always_handlers, run);

  const MemberFunctor deliver = AppFunctor(app, kDeliverMessage);
  const uint32_t last_message = app->messages.last.address;
  for (uint32_t at = app->messages.first.address; at != last_message; at += 4) {
    g.CallAddress(deliver.function, deliver.This(), uint32_t(*At<u32_be>(at)));
  }
  game::app::MessagesClear(&app->messages);

  const MemberFunctor apply = AppFunctor(app, kApplyRequest);
  const uint32_t last_request = app->requests.last.address;
  for (uint32_t at = app->requests.first.address; at != last_request; at += sizeof(Request)) {
    Request* request = At<Request>(at);
    const uint64_t type_key = uint64_t(request->type) << 32 | request->key;
    g.CallAddress(apply.function, apply.This(), type_key,
                  uint64_t(request->delegate.address) << 32);
  }
  game::app::RequestsClear(&app->requests);
}

// App::AddHandler and the like (interface slots 1 to 4).
void QueueAdd(Guest& g, App* app, uint32_t type, const u32_be* key, Delegate* delegate) {
  Request request;
  request.type = type;
  request.key = *key;
  request.delegate.address = g.CallVirtual(delegate, Delegate::kCloneSlot);
  game::app::RequestsPushBack(g, &app->requests, request);
}

// App::Start (interface slot 9): Modes is the first state.
void StartApp(Guest& g, App* app) {
  game::Modes* modes = At<game::Modes>(OperatorNew(g, sizeof(game::Modes)));
  if (modes != nullptr) {
    game::ConstructModes(modes, 4);
  }
  g.CallVirtual(app->states.get(), AppStates::kAddLayerSlot, modes);
}

// App::IsRunning (slot 11)
uint32_t IsAppRunning(Guest& g, App* app) {
  return (g.CallVirtual(app->states.get(), AppStates::kIsEmptySlot) & 0xFF) == 0 ? 1 : 0;
}

// App::OnRunLoopEvent: 0 the run loop restarting, 1 shutting down.
void OnRunLoopEvent(Guest& g, App* app, uint32_t loop, const u32_be* event) {
  using game::app::RunLoop;
  if (*event == 0) {
    DeliverMessage(g, app, AppMessage::kTearDown);
  }
  if (*event == 1) {
    DeliverMessage(g, app, AppMessage::kShutDown);
    guest::StackFrame frame(g.ctx, 128);
    u32_be* key = At<u32_be>(frame.Local(80));
    *key = 8;
    g.CallVirtual(At<void>(loop), RunLoop::kRemoveTickHandlerSlot, key);
    *key = 9;
    g.CallVirtual(At<void>(loop), RunLoop::kRemoveListenerSlot, key);
  }
}

MemberFunctor FunctorFrom(const PPCRegister& high, const PPCRegister& low) {
  MemberFunctor functor;
  functor.function = uint32_t(high.u64 >> 32);
  functor.object = uint32_t(high.u64);
  functor.adjustment = uint32_t(low.u64 >> 32);
  functor.unused = uint32_t(low.u64);
  return functor;
}

uint32_t Element(const PPCRegister& reg) { return uint32_t(reg.u64); }

}  // namespace

#define SBX_APP_STATES_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// The app

// App::SendMessage (interface slot 10)
extern "C" REX_FUNC(sub_820950D8) {
  SBX_APP_STATES_FALLBACK(sub_820950D8)
  App* app = App::FromInterface(ctx.r3.u32);
  game::app::MessagesPushBack(g, &app->messages, *At<u32_be>(ctx.r4.u32));
}

// App::Start
extern "C" REX_FUNC(sub_820937A0) {
  SBX_APP_STATES_FALLBACK(sub_820937A0)
  StartApp(g, App::FromInterface(ctx.r3.u32));
}

// App::IsRunning
extern "C" REX_FUNC(sub_82093808) {
  SBX_APP_STATES_FALLBACK(sub_82093808)
  ctx.r3.u64 = IsAppRunning(g, App::FromInterface(ctx.r3.u32));
}

// App::RunHandler and RunListener: r4 the key and delegate.
extern "C" REX_FUNC(sub_82093848) {
  SBX_APP_STATES_FALLBACK(sub_82093848)
  RunHandler(g, ctx.r3.u32, Element(ctx.r4));
}

extern "C" REX_FUNC(sub_82093890) {
  SBX_APP_STATES_FALLBACK(sub_82093890)
  RunListener(g, ctx.r3.u32, Element(ctx.r4));
}

// App::ForEachMessage: r3 receives the functor, r4/r5 the range, r6/r7 the
// functor.
extern "C" REX_FUNC(sub_82093AC0) {
  SBX_APP_STATES_FALLBACK(sub_82093AC0)
  const uint32_t result = ctx.r3.u32;
  const MemberFunctor functor = FunctorFrom(ctx.r6, ctx.r7);
  const uint32_t last = Element(ctx.r5);
  for (uint32_t at = Element(ctx.r4); at != last; at += 4) {
    g.CallAddress(functor.function, functor.This(), uint32_t(*At<u32_be>(at)));
  }
  *At<MemberFunctor>(result) = functor;
  ctx.r3.u64 = result;
}

// App::ForEachRequest
extern "C" REX_FUNC(sub_82093B40) {
  SBX_APP_STATES_FALLBACK(sub_82093B40)
  const uint32_t result = ctx.r3.u32;
  const MemberFunctor functor = FunctorFrom(ctx.r6, ctx.r7);
  const uint32_t last = Element(ctx.r5);
  for (uint32_t at = Element(ctx.r4); at != last; at += sizeof(Request)) {
    Request* request = At<Request>(at);
    const uint64_t type_key = uint64_t(request->type) << 32 | request->key;
    g.CallAddress(functor.function, functor.This(), type_key,
                  uint64_t(request->delegate.address) << 32);
  }
  *At<MemberFunctor>(result) = functor;
  ctx.r3.u64 = result;
}

// App::DeliverMessage
extern "C" REX_FUNC(sub_82093BC8) {
  SBX_APP_STATES_FALLBACK(sub_82093BC8)
  DeliverMessage(g, At<App>(ctx.r3.u32), ctx.r4.u32);
}

// App::OnRunLoopEvent
extern "C" REX_FUNC(sub_82093C58) {
  SBX_APP_STATES_FALLBACK(sub_82093C58)
  OnRunLoopEvent(g, At<App>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// App::ApplyRequest: r4 the type and key, r5's high word the delegate.
extern "C" REX_FUNC(sub_820941F8) {
  SBX_APP_STATES_FALLBACK(sub_820941F8)
  ApplyRequest(g, At<App>(ctx.r3.u32), uint32_t(ctx.r4.u64 >> 32), Element(ctx.r4),
               uint32_t(ctx.r5.u64 >> 32));
}

// App::Update
extern "C" REX_FUNC(sub_820943D8) {
  SBX_APP_STATES_FALLBACK(sub_820943D8)
  UpdateApp(g, At<App>(ctx.r3.u32));
}

// App::AddHandler, AddToggledHandler, AddAlwaysHandler, AddListener
extern "C" REX_FUNC(sub_82094E58) {
  SBX_APP_STATES_FALLBACK(sub_82094E58)
  QueueAdd(g, App::FromInterface(ctx.r3.u32), 0, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" REX_FUNC(sub_82094EF8) {
  SBX_APP_STATES_FALLBACK(sub_82094EF8)
  QueueAdd(g, App::FromInterface(ctx.r3.u32), 2, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" REX_FUNC(sub_82094F98) {
  SBX_APP_STATES_FALLBACK(sub_82094F98)
  QueueAdd(g, App::FromInterface(ctx.r3.u32), 4, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" REX_FUNC(sub_82095038) {
  SBX_APP_STATES_FALLBACK(sub_82095038)
  QueueAdd(g, App::FromInterface(ctx.r3.u32), 6, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

// The state layers

// The children's functors.
extern "C" REX_FUNC(sub_820ACCB8) {
  SBX_APP_STATES_FALLBACK(sub_820ACCB8)
  ToggleOffChild(g, At<StateLayer>(ctx.r3.u32), At<StateLayer>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_820ACCD8) {
  SBX_APP_STATES_FALLBACK(sub_820ACCD8)
  UpdateChild(g, At<StateLayer>(ctx.r3.u32), At<StateLayer>(ctx.r4.u32), StateSlot::kUpdate);
}

extern "C" REX_FUNC(sub_820ACD40) {
  SBX_APP_STATES_FALLBACK(sub_820ACD40)
  UpdateChild(g, At<StateLayer>(ctx.r3.u32), At<StateLayer>(ctx.r4.u32),
              StateSlot::kUpdateToggled);
}

// StateLayer::IsEmpty (state slot 11): r3 the layer + 4.
extern "C" REX_FUNC(sub_820ACDA8) {
  SBX_APP_STATES_FALLBACK(sub_820ACDA8)
  ctx.r3.u64 = IsLayerEmpty(At<StateLayer>(ctx.r3.u32 - 4)) ? 1 : 0;
}

// OpList::AllocateNodes: an overflowing count throws in the original.
extern "C" REX_FUNC(sub_820ACE68) {
  REX_FUNC_PROLOGUE();
  if (!On() || !AllocationFits(ctx.r3.u32, sizeof(OpNode))) {
    __imp__sub_820ACE68(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(AllocateOpNodes(g, ctx.r3.u32));
}

// OpList::BuyNode
extern "C" REX_FUNC(sub_820ACEE0) {
  SBX_APP_STATES_FALLBACK(sub_820ACEE0)
  ctx.r3.u64 = AddressOf(BuyOpNode(g, At<OpNode>(ctx.r4.u32), At<OpNode>(ctx.r5.u32),
                                   *At<StateOp>(ctx.r6.u32)));
}

// OpList::OpList
extern "C" REX_FUNC(sub_820ACF40) {
  SBX_APP_STATES_FALLBACK(sub_820ACF40)
  OpList* list = At<OpList>(ctx.r3.u32);
  ConstructOpList(g, list);
  ctx.r3.u64 = AddressOf(list);
}

// PtrList::ForEach and OpList::ForEach: as App::ForEachMessage.
extern "C" REX_FUNC(sub_820AD228) {
  SBX_APP_STATES_FALLBACK(sub_820AD228)
  const uint32_t result = ctx.r3.u32;
  const MemberFunctor functor = FunctorFrom(ctx.r6, ctx.r7);
  PtrListNode* last = At<PtrListNode>(Element(ctx.r5));
  for (PtrListNode* node = At<PtrListNode>(Element(ctx.r4)); node != last; node = node->next) {
    g.CallAddress(functor.function, functor.This(), uint32_t(node->value));
  }
  *At<MemberFunctor>(result) = functor;
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_820AD2C8) {
  SBX_APP_STATES_FALLBACK(sub_820AD2C8)
  const uint32_t result = ctx.r3.u32;
  const MemberFunctor functor = FunctorFrom(ctx.r6, ctx.r7);
  OpNode* last = At<OpNode>(Element(ctx.r5));
  for (OpNode* node = At<OpNode>(Element(ctx.r4)); node != last; node = node->next) {
    const uint64_t word = uint64_t(node->op.type) << 32 | node->op.state;
    g.CallAddress(functor.function, functor.This(), word);
  }
  *At<MemberFunctor>(result) = functor;
  ctx.r3.u64 = result;
}

// StateLayer::OnToggleOn and OnToggleOff
extern "C" REX_FUNC(sub_820AD368) {
  SBX_APP_STATES_FALLBACK(sub_820AD368)
  ToggleLayer(g, At<StateLayer>(ctx.r3.u32), StateSlot::kToggleOn, kToggleOnChild);
}

extern "C" REX_FUNC(sub_820AD508) {
  SBX_APP_STATES_FALLBACK(sub_820AD508)
  ToggleLayer(g, At<StateLayer>(ctx.r3.u32), StateSlot::kToggleOff, kToggleOffChild);
}

// OpList::IncSize: an overflow throws in the original.
extern "C" REX_FUNC(sub_820AD5F0) {
  REX_FUNC_PROLOGUE();
  OpList* list = guest::At<OpList>(ctx.r3.u32);
  if (!On() || OpList::kMaxSize - list->size < ctx.r4.u32) {
    __imp__sub_820AD5F0(ctx, base);
    return;
  }
  list->size += ctx.r4.u32;
}

// StateLayer::AddChild
extern "C" REX_FUNC(sub_820AD890) {
  SBX_APP_STATES_FALLBACK(sub_820AD890)
  ctx.r3.u64 = AddChild(g, At<StateLayer>(ctx.r3.u32), ctx.r4.u32);
}

// StateLayer::Push: an overflow throws in the original.
extern "C" REX_FUNC(sub_820AD958) {
  REX_FUNC_PROLOGUE();
  StateLayer* layer = guest::At<StateLayer>(ctx.r3.u32);
  if (!On() || layer->ops.size >= OpList::kMaxSize) {
    __imp__sub_820AD958(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PushState(g, layer, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(&layer->ops);  // As OpList::IncSize leaves it.
}

// StateLayer::ApplyOp
extern "C" REX_FUNC(sub_820ADAE8) {
  SBX_APP_STATES_FALLBACK(sub_820ADAE8)
  StateOp op;
  op.type = uint32_t(ctx.r4.u64 >> 32);
  op.state = Element(ctx.r4);
  ApplyOp(g, At<StateLayer>(ctx.r3.u32), op);
}

// StateLayer::ApplyOps, Update and UpdateToggled
extern "C" REX_FUNC(sub_820ADCF0) {
  SBX_APP_STATES_FALLBACK(sub_820ADCF0)
  ApplyOps(g, At<StateLayer>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820ADD88) {
  SBX_APP_STATES_FALLBACK(sub_820ADD88)
  UpdateLayer(g, At<StateLayer>(ctx.r3.u32), StateSlot::kUpdate, kUpdateChild);
}

extern "C" REX_FUNC(sub_820ADE98) {
  SBX_APP_STATES_FALLBACK(sub_820ADE98)
  UpdateLayer(g, At<StateLayer>(ctx.r3.u32), StateSlot::kUpdateToggled, kUpdateToggledChild);
}

// StateLayer::StateLayer
extern "C" REX_FUNC(sub_820ACFA0) {
  SBX_APP_STATES_FALLBACK(sub_820ACFA0)
  StateLayer* layer = At<StateLayer>(ctx.r3.u32);
  ConstructStateLayer(g, layer, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(layer);
}

// StateLayer::StateLayer(state)
extern "C" REX_FUNC(sub_820ADA60) {
  SBX_APP_STATES_FALLBACK(sub_820ADA60)
  StateLayer* layer = At<StateLayer>(ctx.r3.u32);
  ConstructStateLayerWith(g, layer, ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = AddressOf(layer);
}

// The layer's state interface thunks: r3 the layer + 4.
extern "C" REX_FUNC(sub_820AD5E8) {  // StateLayer_state_slot_5
  SBX_APP_STATES_FALLBACK(sub_820AD5E8)
  ToggleLayer(g, At<StateLayer>(ctx.r3.u32 - 4), StateSlot::kToggleOff, kToggleOffChild);
}

extern "C" REX_FUNC(sub_820ADFA8) {  // StateLayer_state_slot_8
  SBX_APP_STATES_FALLBACK(sub_820ADFA8)
  UpdateLayer(g, At<StateLayer>(ctx.r3.u32 - 4), StateSlot::kUpdate, kUpdateChild);
}

extern "C" REX_FUNC(sub_820ADFB0) {  // StateLayer_state_slot_9
  SBX_APP_STATES_FALLBACK(sub_820ADFB0)
  UpdateLayer(g, At<StateLayer>(ctx.r3.u32 - 4), StateSlot::kUpdateToggled, kUpdateToggledChild);
}

// List::Clear
extern "C" REX_FUNC(sub_82118900) {
  SBX_APP_STATES_FALLBACK(sub_82118900)
  OpList* list = At<OpList>(ctx.r3.u32);
  ClearOpList(g, list);
  ctx.r3.u64 = list->head.address;  // As the original's walk leaves it.
}

// The state stack

// AppStates::AddLayer (slot 1)
extern "C" REX_FUNC(sub_820ADFB8) {
  SBX_APP_STATES_FALLBACK(sub_820ADFB8)
  ctx.r3.u64 = AddLayer(g, At<AppStates>(ctx.r3.u32), ctx.r4.u32);
}

// AppStates::IsEmpty (slot 3): a tail call.
extern "C" REX_FUNC(sub_820AE028) {
  SBX_APP_STATES_FALLBACK(sub_820AE028)
  StateLayer* root = At<AppStates>(ctx.r3.u32)->root;
  g.CallVirtual(&root->state_vtable, StateSlot::kIsEmpty);
}

// AppStates::OnUpdate and OnUpdateToggled
extern "C" REX_FUNC(sub_820AE040) {
  SBX_APP_STATES_FALLBACK(sub_820AE040)
  UpdateLayer(g, At<AppStates>(ctx.r3.u32)->root, StateSlot::kUpdate, kUpdateChild);
}

extern "C" REX_FUNC(sub_820AE048) {
  SBX_APP_STATES_FALLBACK(sub_820AE048)
  UpdateLayer(g, At<AppStates>(ctx.r3.u32)->root, StateSlot::kUpdateToggled,
              kUpdateToggledChild);
}

// AppStates::OnMessage
extern "C" REX_FUNC(sub_820AE050) {
  SBX_APP_STATES_FALLBACK(sub_820AE050)
  OnMessage(g, At<AppStates>(ctx.r3.u32), ctx.r4.u32, *At<u32_be>(ctx.r5.u32));
}

// Delegate::Clone (slot 2)
extern "C" REX_FUNC(sub_820AE1D0) {
  SBX_APP_STATES_FALLBACK(sub_820AE1D0)
  ctx.r3.u64 = CloneDelegate(g, At<Delegate>(ctx.r3.u32));
}

// AppStates::AppStates
extern "C" REX_FUNC(sub_820AE230) {
  SBX_APP_STATES_FALLBACK(sub_820AE230)
  AppStates* states = At<AppStates>(ctx.r3.u32);
  ConstructAppStates(g, states, At<u32_be>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(states);
}

// AppStates::Create
extern "C" REX_FUNC(sub_820AE380) {
  SBX_APP_STATES_FALLBACK(sub_820AE380)
  ctx.r3.u64 = CreateAppStates(g, ctx.r3.u32);
}
