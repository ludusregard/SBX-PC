// App framework types: the run loop, the app, its state stack, and the guest
// std::map/vector/list instantiations they use.

#pragma once

#include "game/std_types.h"

namespace game {
struct SkinningSetUp;
}

namespace game::app {

using guest::ptr;
using guest::u32_be;

// Delegates and functors

// Slot 1 Invoke, slot 2 Clone. The run loop keeps a copy of the one it's given.
struct Delegate {
  static constexpr uint32_t kVtable = 0x820028DC;
  static constexpr uint32_t kBaseVtable = 0x82000AC0;  // Left by its destructor (the functors' base).
  static constexpr uint32_t kInvokeSlot = 1;
  static constexpr uint32_t kCloneSlot = 2;

  u32_be vtable;
  u32_be object;
  u32_be function;
};
GUEST_SIZE(Delegate, 12);

// A worker pool job. The pool calls slots 1 (started), 2, 3 (done) in turn.
// The job's payload follows it (a ThreadCall, a Delegate).
struct PoolJob {
  static constexpr uint32_t kVtable = 0x82002820;
  static constexpr uint32_t kSecondVtable = 0x82002818;

  u32_be vtable;
  u32_be second_vtable;
  u32_be unknown_8;  // Slot 2's word.
  u32_be state;      // 0 new; 1, 2, 3 by slot.
  uint8_t unknown_16;
  uint8_t unknown_17;  // 1 when made; slot 1's flag.
  uint8_t unknown_18;  // Set by slot 1.
  uint8_t unknown_19;
  u32_be result;  // Slot 1's word.
};
GUEST_SIZE(PoolJob, 24);

// A member-function delegate (the framework's own tick handler).
struct MemberDelegate {
  static constexpr uint32_t kVtable = 0x82000BAC;
  static constexpr uint32_t kBaseVtable = 0x82000AC0;  // What its destructor leaves.

  u32_be vtable;
  u32_be object;
  u32_be function;
  u32_be adjustment;
};
GUEST_SIZE(MemberDelegate, 16);

// A member functor as std::for_each takes it (passed in two registers).
struct MemberFunctor {
  u32_be function;
  u32_be object;
  u32_be adjustment;
  u32_be unused;  // Copied, never read.

  uint32_t This() const { return object + adjustment; }
};
GUEST_SIZE(MemberFunctor, 16);

// The run loop's functor (one register): r3 = object.
struct Functor {
  u32_be function;
  u32_be object;
};
GUEST_SIZE(Functor, 8);

// std::map<unsigned, Delegate*> (the handler maps)

struct HandlerNode {
  static constexpr uint8_t kRed = 0;
  static constexpr uint8_t kBlack = 1;

  ptr<HandlerNode> left;
  ptr<HandlerNode> parent;
  ptr<HandlerNode> right;
  u32_be key;
  ptr<Delegate> delegate;
  uint8_t color;
  uint8_t is_head;  // The head (end) node, and the leaves' stand-in.
  uint8_t unknown_22[2];
};
GUEST_SIZE(HandlerNode, 24);
GUEST_OFFSET(HandlerNode, key, 12);
GUEST_OFFSET(HandlerNode, color, 20);
GUEST_OFFSET(HandlerNode, is_head, 21);

// The head's parent is the root, its left the first node, its right the last.
struct HandlerMap {
  static constexpr uint32_t kMaxSize = 0x1FFFFFFE;

  u32_be allocator;  // Never read.
  ptr<HandlerNode> head;
  u32_be size;
};
GUEST_SIZE(HandlerMap, 12);

// A checked iterator: the map, then the node.
struct HandlerMapIterator {
  ptr<HandlerMap> map;
  ptr<HandlerNode> node;
};
GUEST_SIZE(HandlerMapIterator, 8);

// What std::map::insert returns.
struct HandlerMapInsertResult {
  HandlerMapIterator where;
  uint8_t inserted;
  uint8_t unknown_9[3];
};
GUEST_SIZE(HandlerMapInsertResult, 12);

// std::vector<Request> and std::vector<unsigned>

// A handler added (even types) or removed (odd types) at the end of a pass.
struct Request {
  u32_be type;
  u32_be key;
  ptr<Delegate> delegate;
};
GUEST_SIZE(Request, 12);

template <typename T>
struct Vector {
  u32_be allocator;  // Never read.
  ptr<T> first;
  ptr<T> last;
  ptr<T> end;
};
using RequestVector = Vector<Request>;
using MessageVector = Vector<u32_be>;
GUEST_SIZE(RequestVector, 16);

// A checked iterator: the vector, then the element.
template <typename T>
struct VectorIterator {
  ptr<Vector<T>> vector;
  ptr<T> element;
};
GUEST_SIZE(VectorIterator<u32_be>, 8);

// std::list<StateOp> (a layer's operation queue)

// Applied after the layer's update.
struct StateOp {
  static constexpr uint32_t kAddLayer = 0;
  static constexpr uint32_t kPop = 1;
  static constexpr uint32_t kPush = 2;
  static constexpr uint32_t kReplace = 3;

  u32_be type;
  u32_be state;
};
GUEST_SIZE(StateOp, 8);

struct OpNode {
  ptr<OpNode> next;
  ptr<OpNode> previous;
  StateOp op;
};
GUEST_SIZE(OpNode, 16);

struct OpList {
  static constexpr uint32_t kMaxSize = 0x1FFFFFFF;

  u32_be allocator;  // Never read.
  ptr<OpNode> head;
  u32_be size;
};
GUEST_SIZE(OpList, 12);

// The state stack

// A state's vtable slots (each but 0 given r4 = the layer).
struct StateSlot {
  static constexpr uint32_t kOnEnter = 1;
  static constexpr uint32_t kOnExit = 2;
  static constexpr uint32_t kToggleOn = 3;  // Message 0.
  static constexpr uint32_t kStep = 4;      // Message 1.
  static constexpr uint32_t kToggleOff = 5; // Message 2.
  static constexpr uint32_t kOnCovered = 6;
  static constexpr uint32_t kOnUncovered = 7;
  static constexpr uint32_t kUpdate = 8;
  static constexpr uint32_t kUpdateToggled = 9;
  static constexpr uint32_t kTick = 10;
  static constexpr uint32_t kIsEmpty = 11;
};

// A state stack layer. Through its interface at +4 the layer is a state
// itself, forwarding each slot to its states and children.
struct StateLayer {
  static constexpr uint32_t kVtable = 0x820028B4;
  static constexpr uint32_t kStateVtable = 0x82002884;

  u32_be vtable;
  u32_be state_vtable;  // The layer as a state.
  u32_be owner;         // The app's interface at app + 16.
  PtrList children;     // Child layers.
  PtrList states;       // States, the top first.
  OpList ops;
};
GUEST_SIZE(StateLayer, 48);
GUEST_OFFSET(StateLayer, children, 12);
GUEST_OFFSET(StateLayer, states, 24);
GUEST_OFFSET(StateLayer, ops, 36);

// The app's state stack (the app's +116).
struct AppStates {
  static constexpr uint32_t kVtable = 0x820028CC;
  static constexpr uint32_t kAddLayerSlot = 1;
  static constexpr uint32_t kIsEmptySlot = 3;

  u32_be vtable;
  u32_be app;  // The app's object its set-up block gave (slot 2: a layer's owner).
  ptr<StateLayer> root;
};
GUEST_SIZE(AppStates, 12);

// The app

// The app's services interface (app + 16, kept in [0x826AD970] by
// SaveInterface::Init).
struct AppServicesSlot {
  static constexpr uint32_t kUsers = 2;
  static constexpr uint32_t kSaveDevices = 3;
  static constexpr uint32_t kWorkerPool = 4;
  static constexpr uint32_t kSoundManager = 12;
};

// The app's interface (app + 20, the framework's +120).
struct AppInterfaceSlot {
  static constexpr uint32_t kAddListener = 1;
  static constexpr uint32_t kAddAlwaysHandler = 2;
  static constexpr uint32_t kAddToggledHandler = 3;
  static constexpr uint32_t kAddHandler = 4;
  static constexpr uint32_t kRemoveListener = 5;
  static constexpr uint32_t kRemoveToggledHandler = 7;
  static constexpr uint32_t kRemoveHandler = 8;
  static constexpr uint32_t kStart = 9;
  static constexpr uint32_t kSendMessage = 10;
  static constexpr uint32_t kIsRunning = 11;
};

// The app's messages to its listeners.
struct AppMessage {
  static constexpr uint32_t kToggleOn = 0;
  static constexpr uint32_t kStep = 1;
  static constexpr uint32_t kToggleOff = 2;
  static constexpr uint32_t kTearDown = 5;
  static constexpr uint32_t kShutDown = 6;
};

struct App {
  static constexpr uint32_t kServicesOffset = 16;
  static constexpr uint32_t kInterfaceOffset = 20;

  u32_be vtable;
  u32_be interfaces[5];   // +4 to +20; +16 the services interface, +20 the app's interface.
  u32_be framework_input; // The framework's +36 interface (its slot 1 the input manager; the
                          // services interface's slots 2 and 3 call its slots 9 and 10).
  HandlerMap handlers;         // Run while the toggle is clear or a step was asked.
  HandlerMap toggled_handlers; // Run while the toggle is set.
  HandlerMap always_handlers;  // Run every pass.
  HandlerMap listeners;        // Given each message.
  MessageVector messages;
  u32_be message;  // The message being delivered (the listeners get its address).
  RequestVector requests;
  uint8_t toggled;  // Flipped by player 1's Start.
  uint8_t step;     // Back while toggled: one pass of the handlers.
  uint8_t unknown_114[2];
  ptr<AppStates> states;
  u32_be camera;         // A camera (368 bytes, sub_820A8B00).
  u32_be sound_manager;  // sub_82119D08's.
  u32_be movie;          // 312 bytes, sub_820AE970.

  static App* FromInterface(uint32_t address) {
    return guest::At<App>(address - kInterfaceOffset);
  }
  uint32_t Interface() { return guest::AddressOf(this) + kInterfaceOffset; }
  static App* FromServices(uint32_t address) { return guest::At<App>(address - kServicesOffset); }
  uint32_t Services() { return guest::AddressOf(this) + kServicesOffset; }
};
GUEST_SIZE(App, 132);
GUEST_OFFSET(App, framework_input, 24);
GUEST_OFFSET(App, handlers, 28);
GUEST_OFFSET(App, toggled_handlers, 40);
GUEST_OFFSET(App, always_handlers, 52);
GUEST_OFFSET(App, listeners, 64);
GUEST_OFFSET(App, messages, 76);
GUEST_OFFSET(App, message, 92);
GUEST_OFFSET(App, requests, 96);
GUEST_OFFSET(App, toggled, 112);
GUEST_OFFSET(App, states, 116);
GUEST_OFFSET(App, camera, 120);
GUEST_OFFSET(App, movie, 128);

// The run loop

// App::Run's run loop, on its caller's stack. Tick handlers run in key order;
// requests made during a pass are applied at its end.
struct RunLoop {
  static constexpr uint32_t kVtable = 0x82000FE0;
  static constexpr uint32_t kAddListenerSlot = 1;
  static constexpr uint32_t kAddTickHandlerSlot = 2;
  static constexpr uint32_t kRemoveListenerSlot = 3;
  static constexpr uint32_t kRemoveTickHandlerSlot = 4;
  static constexpr uint32_t kSendEventSlot = 7;

  u32_be vtable;
  HandlerMap tick_handlers;
  HandlerMap listeners;
  RequestVector requests;
  u32_be unknown_44;
  uint8_t unknown_48[3];
  uint8_t unknown_51;
};
GUEST_SIZE(RunLoop, 52);
GUEST_OFFSET(RunLoop, tick_handlers, 4);
GUEST_OFFSET(RunLoop, listeners, 16);
GUEST_OFFSET(RunLoop, requests, 28);

// framework.cpp

// HandlerMap::HandlerMap: returns its head.
HandlerNode* ConstructHandlerMap(guest::Guest& g, HandlerMap* map);
// HandlerMap::ForEach: key and delegate passed in one register.
void HandlerMapForEach(guest::Guest& g, HandlerMapIterator first, HandlerNode* last,
                       const MemberFunctor& functor);
// HandlerMap::Insert
HandlerMapInsertResult HandlerMapInsert(guest::Guest& g, HandlerMap* map, uint32_t key,
                                        uint32_t delegate);
// HandlerMap::~HandlerMap: every node and the head freed.
void HandlerMapDestroy(guest::Guest& g, HandlerMap* map);
// Releases the removed handler's delegate.
void HandlerMapRemove(guest::Guest& g, HandlerMap* map, uint32_t key);
void RequestsPushBack(guest::Guest& g, RequestVector* requests, const Request& request);
void RequestsClear(RequestVector* requests);
void MessagesPushBack(guest::Guest& g, MessageVector* messages, uint32_t message);
void MessagesClear(MessageVector* messages);
// main (sub_82090108): the game's run; its exit code.
uint32_t GameMain(guest::Guest& g);
// TickHandler::Invoke (sub_8209A1C0): the handler's delegate invoked with the
// run loop (frame_state_diff.cpp's wrapper).
void TickHandlerInvoke(guest::Guest& g, uint32_t loop, uint32_t delegate);
// Renderer::DrawFrame (sub_82091FB0) and Renderer::WaitForFrame
// (sub_82092E60): `driver` the frame driver (subtick's wrappers).
void RendererDrawFrame(guest::Guest& g, uint32_t driver);
void RendererWaitForFrame(guest::Guest& g, uint32_t driver);
// Scene::Update (sub_82098DF0) and Scene::Draw (sub_82098E68): `scene` the
// scene, `frame_driver` the frame driver's interface (title_screen.cpp's and
// game_messages.cpp's wrappers).
void UpdateScene(guest::Guest& g, uint32_t scene);
void DrawScene(guest::Guest& g, uint32_t scene, uint32_t frame_driver, uint32_t frame);
// The release helpers (sub_82090410, sub_82090460): the object in *slot
// deleted through its virtual 0 (the graphics service's: 4), the slot cleared.
void DeleteAndClearSlot(guest::Guest& g, u32_be* slot);
void DeleteGraphicsAndClearSlot(guest::Guest& g, u32_be* slot);
// Job::Wait (sub_82095138): a posted job waits for its owner to hand it back.
void WaitForJob(guest::Guest& g, PoolJob* job);
// MessageVector::Allocate (sub_82118650): room for `count` words.
uint32_t AllocateMessageWords(guest::Guest& g, uint32_t count);
// Skinning::Run (sub_82571858).
void SkinningRun(guest::Guest& g, SkinningSetUp* set_up);
// DebugFont::Print (sub_82571F28): guest addresses; the variadic arguments are
// the caller's r6 to r10 (stored in its argument area) and its stack.
void DebugFontPrint(guest::Guest& g, uint32_t list, uint32_t queue, uint32_t format);

// app_states.cpp, app_start_up.cpp

// AppStates::Create: 0 on failure.
uint32_t CreateAppStates(guest::Guest& g, uint32_t set_up);
// App::App: set_up +0 the run loop, +4 the framework's +36 interface.
void ConstructApp(guest::Guest& g, App* app, uint32_t set_up);

}  // namespace game::app
