// The app framework (--native_framework): main, the run loop (App::Run), the
// framework's set-up and service factories, the frame start, its getters and
// interface thunks, and the C++ library containers the run loop and the app
// use (game/app.h).
//
// The containers' error paths (an allocation count too big, a container too
// long) are left to the recompiled functions, run from the start. The checked
// iterators' traps only log in the recompiled code, so ours have none.

#include "base/settings.h"
#include "game/app.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_framework, true, "Overrides", "Runtime", "App framework and run loop.");

#define SBX_FRAMEWORK_FALLBACK(name)       \
  REX_FUNC_PROLOGUE();                     \
  if (!SBX_GET(native_framework)) {        \
    __imp__##name(ctx, base);              \
    return;                                \
  }                                        \
  guest::Guest g(ctx, base);

// Getters: the object's byte or word at `offset`.
#define SBX_FRAMEWORK_BYTE(name, offset)                         \
  extern "C" REX_FUNC(name) {                                    \
    SBX_FRAMEWORK_FALLBACK(name)                                 \
    ctx.r3.u64 = *guest::At<uint8_t>(ctx.r3.u32 + (offset));     \
  }
#define SBX_FRAMEWORK_WORD(name, offset)                             \
  extern "C" REX_FUNC(name) {                                        \
    SBX_FRAMEWORK_FALLBACK(name)                                     \
    ctx.r3.u64 = *guest::At<guest::u32_be>(ctx.r3.u32 + (offset));   \
  }
// r3 is an interface `adjust` bytes into the framework; returns the
// framework's word at `offset`.
#define SBX_FRAMEWORK_THUNK(name, adjust, offset)                                 \
  extern "C" REX_FUNC(name) {                                                     \
    SBX_FRAMEWORK_FALLBACK(name)                                                  \
    ctx.r3.u64 = *guest::At<guest::u32_be>(ctx.r3.u32 - (adjust) + (offset));     \
  }

SBX_FRAMEWORK_BYTE(sub_82090840, 133)  // Read by App::Run.
SBX_FRAMEWORK_BYTE(sub_82090848, 134)
SBX_FRAMEWORK_WORD(sub_82467570, 60)
SBX_FRAMEWORK_WORD(sub_82090850, 64)
SBX_FRAMEWORK_WORD(sub_82090858, 80)
SBX_FRAMEWORK_WORD(sub_82472750, 68)
SBX_FRAMEWORK_WORD(sub_8246CD28, 44)

SBX_FRAMEWORK_THUNK(sub_82090908, 12, 64)  // +36 interface, slot 1: the input manager
SBX_FRAMEWORK_THUNK(sub_82090900, 44, 68)  // +52 interface, slot 2: the renderer
SBX_FRAMEWORK_THUNK(sub_82090910, 28, 44)  // +52 interface, slot 1: the worker pool
SBX_FRAMEWORK_THUNK(sub_820908B8, 16, 68)  // +24 interface, slot 4
SBX_FRAMEWORK_THUNK(sub_82090938, 32, 60)  // +52 interface, slot 3: the scene
SBX_FRAMEWORK_THUNK(sub_820909B0, 28, 68)  // +36 interface, slot 2: the renderer
SBX_FRAMEWORK_THUNK(sub_820909B8, 12, 44)  // +36 interface, slot 4: the worker pool
SBX_FRAMEWORK_THUNK(sub_820909D8, 16, 60)  // +36 interface, slot 3: the scene

namespace {

using game::app::App;
using game::app::Delegate;
using game::app::Functor;
using game::app::HandlerMap;
using game::app::HandlerMapInsertResult;
using game::app::HandlerMapIterator;
using game::app::HandlerNode;
using game::app::MemberDelegate;
using game::app::MemberFunctor;
using game::app::MessageVector;
using game::app::Request;
using game::app::RequestVector;
using game::app::RunLoop;
using game::app::Vector;
using game::app::VectorIterator;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::ptr;
using guest::u32_be;

bool On() { return SBX_GET(native_framework); }

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return g.Call(sub_8258C000, bytes); }
void OperatorDelete(Guest& g, uint32_t block) { g.Call(sub_8258C868, block); }

// --- The debug font ---

struct DebugFontPosition {
  u32_be x, y;
  u32_be line_x, line_y;
};
constexpr uint32_t kDebugFontPosition = 0x8296E140;

void SetDebugFontPosition(uint32_t x, uint32_t y) {
  DebugFontPosition* position = At<DebugFontPosition>(kDebugFontPosition);
  position->line_x = x;
  position->line_y = y;
  position->x = x;
  position->y = y;
}

// --- std::map<unsigned, Delegate*> ---

// Otherwise the allocators throw: the original's path.
bool AllocationFits(uint32_t count, uint32_t bytes) {
  return count == 0 || 0xFFFFFFFFu / count >= bytes;
}

// HandlerMap::AllocateNodes
HandlerNode* AllocateNodes(Guest& g, uint32_t count) {
  return At<HandlerNode>(OperatorNew(g, count * uint32_t(sizeof(HandlerNode))));
}

// HandlerMap::NewHead
HandlerNode* NewHead(Guest& g) {
  HandlerNode* head = AllocateNodes(g, 1);
  if (head != nullptr) {
    head->left = nullptr;
    head->parent = nullptr;
    head->right = nullptr;
    head->color = HandlerNode::kBlack;
    head->is_head = 0;
  }
  return head;
}

// HandlerMap::HandlerMap
HandlerNode* ConstructMap(Guest& g, HandlerMap* map) {
  HandlerNode* head = NewHead(g);
  map->head = head;
  head->is_head = 1;
  map->head->parent = map->head;
  map->head->left = map->head;
  map->head->right = map->head;
  map->size = 0;
  return head;
}

// HandlerMap::NewNode
HandlerNode* NewNode(Guest& g, HandlerNode* left, HandlerNode* parent, HandlerNode* right,
                     uint32_t key, uint32_t delegate, uint8_t color) {
  HandlerNode* node = AllocateNodes(g, 1);
  if (node != nullptr) {
    node->left = left;
    node->parent = parent;
    node->right = right;
    node->key = key;
    node->color = color;
    node->is_head = 0;
    node->delegate.address = delegate;
  }
  return node;
}

// HandlerMap::Iterator::operator++: the end stays where it is.
void Increment(HandlerMapIterator& it) {
  HandlerNode* node = it.node;
  if (node->is_head) {
    return;
  }
  HandlerNode* next = node->right;
  if (!next->is_head) {
    while (!next->left->is_head) {
      next = next->left;
    }
  } else {
    next = node->parent;
    while (!next->is_head && it.node.get() == next->right.get()) {
      it.node = next;
      next = next->parent;
    }
  }
  it.node = next;
}

// HandlerMap::Iterator::operator--
void Decrement(HandlerMapIterator& it) {
  HandlerNode* node = it.node;
  if (node->is_head) {
    it.node = node->right;
    return;
  }
  HandlerNode* previous = node->left;
  if (!previous->is_head) {
    while (!previous->right->is_head) {
      previous = previous->right;
    }
    it.node = previous;
    return;
  }
  previous = node->parent;
  while (!previous->is_head && it.node.get() == previous->left.get()) {
    it.node = previous;
    previous = previous->parent;
  }
  if (!it.node->is_head) {
    it.node = previous;
  }
}

// HandlerMap::RotateRight
void RotateRight(HandlerMap* map, HandlerNode* node) {
  HandlerNode* child = node->left;
  node->left = child->right;
  if (!child->right->is_head) {
    child->right->parent = node;
  }
  child->parent = node->parent;
  if (node == map->head->parent.get()) {
    map->head->parent = child;
  } else if (node == node->parent->right.get()) {
    node->parent->right = child;
  } else {
    node->parent->left = child;
  }
  child->right = node;
  node->parent = child;
}

// HandlerMap::RotateLeft
void RotateLeft(HandlerMap* map, HandlerNode* node) {
  HandlerNode* child = node->right;
  node->right = child->left;
  if (!child->left->is_head) {
    child->left->parent = node;
  }
  child->parent = node->parent;
  if (node == map->head->parent.get()) {
    map->head->parent = child;
  } else if (node == node->parent->left.get()) {
    node->parent->left = child;
  } else {
    node->parent->right = child;
  }
  child->left = node;
  node->parent = child;
}

// HandlerMap::InsertNode: doesn't check for a full map (the adapter leaves
// that to the original).
HandlerMapIterator InsertNode(Guest& g, HandlerMap* map, bool add_left, HandlerNode* where,
                              uint32_t key, uint32_t delegate) {
  HandlerNode* head = map->head;
  HandlerNode* node = NewNode(g, head, where, head, key, delegate, HandlerNode::kRed);
  map->size += 1;
  if (where == map->head.get()) {
    map->head->parent = node;
    map->head->left = node;
    map->head->right = node;
  } else if (add_left) {
    where->left = node;
    if (where == map->head->left.get()) {
      map->head->left = node;
    }
  } else {
    where->right = node;
    if (where == map->head->right.get()) {
      map->head->right = node;
    }
  }

  HandlerNode* x = node;
  while (x->parent->color == HandlerNode::kRed) {
    HandlerNode* parent = x->parent;
    HandlerNode* grandparent = parent->parent;
    const bool on_left = parent == grandparent->left.get();
    HandlerNode* uncle = on_left ? grandparent->right : grandparent->left;
    if (uncle->color == HandlerNode::kRed) {
      x->parent->color = HandlerNode::kBlack;
      uncle->color = HandlerNode::kBlack;
      x->parent->parent->color = HandlerNode::kRed;
      x = x->parent->parent;
    } else if (on_left) {
      if (x == parent->right.get()) {
        x = parent;
        RotateLeft(map, x);
      }
      x->parent->color = HandlerNode::kBlack;
      x->parent->parent->color = HandlerNode::kRed;
      RotateRight(map, x->parent->parent);
    } else {
      if (x == parent->left.get()) {
        x = parent;
        RotateRight(map, x);
      }
      x->parent->color = HandlerNode::kBlack;
      x->parent->parent->color = HandlerNode::kRed;
      RotateLeft(map, x->parent->parent);
    }
  }
  HandlerMapIterator result;
  result.node = node;
  result.map = map;
  map->head->parent->color = HandlerNode::kBlack;
  return result;
}

// --- std::vector<T> (the requests and the messages) ---

template <typename T>
struct VectorLimits;
template <>
struct VectorLimits<u32_be> {
  static constexpr uint32_t kMaxSize = 0x3FFFFFFF;
};
template <>
struct VectorLimits<Request> {
  static constexpr uint32_t kMaxSize = 0x15555555;
};

// The vectors walk their elements by guest address: the game's copies into
// new places skip a null address (placement new), so a block that failed to
// allocate is written to as the original does.
template <typename T>
constexpr uint32_t kElement = uint32_t(sizeof(T));

template <typename T>
uint32_t Between(uint32_t from, uint32_t to) {
  return uint32_t(int32_t(to - from) / int32_t(kElement<T>));
}

template <typename T>
uint32_t Size(Vector<T>* vector) {
  return vector->first.address == 0 ? 0 : Between<T>(vector->first.address, vector->last.address);
}

template <typename T>
uint32_t Capacity(Vector<T>* vector) {
  return vector->first.address == 0 ? 0 : Between<T>(vector->first.address, vector->end.address);
}

template <typename T>
void ConstructAt(uint32_t address, const T& value) {
  if (address != 0) {
    *At<T>(address) = value;
  }
}

// MessageVector::Allocate
uint32_t AllocateMessages(Guest& g, uint32_t count) {
  return OperatorNew(g, count * kElement<u32_be>);
}

uint32_t AllocateElements(Guest& g, MessageVector*, uint32_t count) {
  return AllocateMessages(g, count);
}
uint32_t AllocateElements(Guest& g, RequestVector*, uint32_t count) {
  return g.Call(sub_820993A8, count, 0u);  // PtrList::AllocateNodes (12 bytes each)
}

// Moves [from, to) up to end at `to_end`, last first.
void CopyBackward(Guest&, MessageVector*, uint32_t from, uint32_t to, uint32_t to_end) {
  const uint32_t shift = to_end - to;
  for (uint32_t at = to; at != from;) {
    at -= kElement<u32_be>;
    *At<u32_be>(at + shift) = *At<u32_be>(at);
  }
}
// std::copy_backward of requests (sub_82091E28)
uint32_t CopyRequestsBackward(uint32_t from, uint32_t to, uint32_t to_end) {
  const uint32_t count = uint32_t(int32_t(to - from) / int32_t(sizeof(Request)));
  const uint32_t shift = to_end - to;
  for (uint32_t at = to; at != from;) {
    at -= sizeof(Request);
    const Request* source = At<Request>(at);
    Request* copy = At<Request>(at + shift);
    copy->type = uint32_t(source->type);
    copy->key = uint32_t(source->key);
    copy->delegate.address = source->delegate.address;
  }
  return to_end - count * uint32_t(sizeof(Request));
}

void CopyBackward(Guest&, RequestVector*, uint32_t from, uint32_t to, uint32_t to_end) {
  CopyRequestsBackward(from, to, to_end);
}

// Vector::InsertN: the adapters leave a vector that would grow too long to
// the original.
template <typename T>
void InsertN(Guest& g, Vector<T>* vector, uint32_t where, uint32_t count, const T& value_in) {
  constexpr uint32_t kSize = kElement<T>;
  const T value = value_in;  // Read first: it may be one of the elements.
  const uint32_t capacity = Capacity(vector);
  if (count == 0) {
    return;
  }
  if (VectorLimits<T>::kMaxSize - Size(vector) < count) {
    g.Call(sub_821193E8);  // The length error.
    return;
  }

  if (capacity < Size(vector) + count) {
    // Half as big again, or as big as needed.
    const uint32_t grow = capacity >> 1;
    uint32_t new_capacity = 0;
    if (VectorLimits<T>::kMaxSize - grow >= capacity) {
      new_capacity = grow + capacity;
    }
    if (new_capacity < Size(vector) + count) {
      new_capacity = Size(vector) + count;
    }
    const uint32_t block = AllocateElements(g, vector, new_capacity);
    uint32_t to = block;
    for (uint32_t from = vector->first.address; from != where; from += kSize, to += kSize) {
      ConstructAt(to, *At<T>(from));
    }
    uint32_t fill = to;
    for (uint32_t n = count; n != 0; n--, fill += kSize) {
      ConstructAt(fill, value);
    }
    const uint32_t last = vector->last.address;
    to += count * kSize;
    for (uint32_t from = where; from != last; from += kSize, to += kSize) {
      ConstructAt(to, *At<T>(from));
    }
    const uint32_t old_block = vector->first.address;
    const uint32_t new_size = Size(vector) + count;
    if (old_block != 0) {
      OperatorDelete(g, old_block);
    }
    vector->first.address = block;
    vector->end.address = block + new_capacity * kSize;
    vector->last.address = block + new_size * kSize;
    return;
  }

  const uint32_t last = vector->last.address;
  const uint32_t bytes = count * kSize;
  if (Between<T>(where, last) < count) {
    // Fewer elements after `where` than copies.
    for (uint32_t from = where, to = where + bytes; from != last; from += kSize, to += kSize) {
      ConstructAt(to, *At<T>(from));
    }
    uint32_t fill = vector->last.address;
    for (uint32_t n = count - Between<T>(where, vector->last.address); n != 0;
         n--, fill += kSize) {
      ConstructAt(fill, value);
    }
    vector->last.address = vector->last.address + bytes;
    const uint32_t old_last = vector->last.address - bytes;
    for (uint32_t at = where; at != old_last; at += kSize) {
      *At<T>(at) = value;
    }
    return;
  }

  const uint32_t moved = last - bytes;
  uint32_t to = vector->last.address;
  for (uint32_t from = moved; from != last; from += kSize, to += kSize) {
    ConstructAt(to, *At<T>(from));
  }
  vector->last.address = to;
  CopyBackward(g, vector, where, moved, last);
  for (uint32_t at = where; at != where + bytes; at += kSize) {
    *At<T>(at) = value;
  }
}

// Vector::Insert
template <typename T>
VectorIterator<T> Insert(Guest& g, Vector<T>* vector, uint32_t where, const T& value) {
  uint32_t index = 0;
  if (vector->first.address != 0 && Size(vector) != 0) {
    index = Between<T>(vector->first.address, where);
  }
  InsertN(g, vector, where, 1, value);
  VectorIterator<T> result;
  result.vector = vector;
  result.element.address = vector->first.address + index * kElement<T>;
  return result;
}

// Vector::PushBack.
template <typename T>
void PushBack(Guest& g, Vector<T>* vector, const T& value) {
  if (vector->first.address != 0 && Size(vector) < Capacity(vector)) {
    ConstructAt(vector->last.address, value);
    vector->last.address = vector->last.address + kElement<T>;
    return;
  }
  Insert(g, vector, vector->last.address, value);
}

// Vector::Erase
template <typename T>
void Erase(Vector<T>* vector, uint32_t from, uint32_t to) {
  if (from == to) {
    return;
  }
  const uint32_t last = vector->last.address;
  const uint32_t new_last = from + Between<T>(to, last) * kElement<T>;
  for (uint32_t at = to; at != last; at += kElement<T>) {
    *At<T>(from + (at - to)) = *At<T>(at);
  }
  vector->last.address = new_last;
}

// Vector::Clear.
template <typename T>
void Clear(Vector<T>* vector) {
  Erase(vector, vector->first.address, vector->last.address);
}

// A vector iterator passed in one register.
template <typename T>
uint64_t Word(const VectorIterator<T>& it) {
  return uint64_t(it.vector.address) << 32 | it.element.address;
}
uint64_t Word(const HandlerMapIterator& it) {
  return uint64_t(it.map.address) << 32 | it.node.address;
}
// The element (or node) of an iterator passed in one register.
uint32_t Element(const PPCRegister& reg) { return uint32_t(reg.u64); }

// --- The run loop ---

// ForEachTickHandler: key and delegate in one register, in key order.
void ForEachTickHandler(Guest& g, HandlerMapIterator it, HandlerNode* last,
                        const Functor& functor) {
  while (it.node.get() != last) {
    HandlerNode* node = it.node;
    const uint64_t entry = uint64_t(node->key) << 32 | node->delegate.address;
    g.CallAddress(functor.function, uint32_t(functor.object), entry);
    Increment(it);
  }
}

// ForEachRequest: type and key in one register, the delegate in the high
// word of the next.
void ForEachRequest(Guest& g, uint32_t first, uint32_t last, const Functor& functor) {
  for (uint32_t at = first; at != last; at += kElement<Request>) {
    Request* request = At<Request>(at);
    const uint64_t type_key = uint64_t(request->type) << 32 | request->key;
    const uint64_t delegate = uint64_t(request->delegate.address) << 32;
    g.CallAddress(functor.function, uint32_t(functor.object), type_key, delegate);
  }
}

}  // namespace

// HandlerMap's erase by key. The map's find and erase stay recompiled.
void game::app::HandlerMapRemove(Guest& g, HandlerMap* map, uint32_t key) {
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t key_at = frame.Local(80);
  const uint32_t found_at = frame.Local(88);
  *At<u32_be>(key_at) = key;
  g.Call(sub_820920B0, found_at, map, key_at);  // HandlerMap::Find
  HandlerMapIterator* found = At<HandlerMapIterator>(found_at);
  if (found->node.get() == map->head.get()) {
    return;
  }
  g.Call(sub_82090410, &found->node->delegate);  // The delegate released
  g.Call(sub_82092148, found_at, map, Word(*found));  // HandlerMap::Erase
}

namespace {

using game::app::HandlerMapRemove;

// RunLoop::ApplyRequest: 0 and 2 add a tick handler and a listener, 1 and
// 3 remove them.
void ApplyRunLoopRequest(Guest& g, RunLoop* loop, uint32_t type, uint32_t key,
                         uint32_t delegate) {
  switch (type) {
    case 0:
      game::app::HandlerMapInsert(g, &loop->tick_handlers, key, delegate);
      break;
    case 1:
      HandlerMapRemove(g, &loop->tick_handlers, key);
      break;
    case 2:
      game::app::HandlerMapInsert(g, &loop->listeners, key, delegate);
      break;
    case 3:
      HandlerMapRemove(g, &loop->listeners, key);
      break;
    default:
      break;
  }
}

// RunLoop::AddTickHandler (request 0) and AddListener (request 2): queued
// for the pass's end.
void QueueAdd(Guest& g, RunLoop* loop, uint32_t type, const u32_be* key, Delegate* delegate) {
  Request request;
  request.type = type;
  request.key = *key;
  request.delegate.address = g.CallVirtual(delegate, Delegate::kCloneSlot);
  game::app::RequestsPushBack(g, &loop->requests, request);
}

// The framework's vtable slots.
constexpr uint32_t kFrameworkInitSlot = 1;
constexpr uint32_t kFrameworkStartSlot = 2;
constexpr uint32_t kFrameworkShutDownSlot = 3;
constexpr uint32_t kFrameworkRestartSlot = 4;  // Whether to start again.
constexpr uint32_t kFrameworkQuitSlot = 5;     // Whether to stop.
// The run loop's.

constexpr uint32_t kTickHandlerInvoke = 0x8209A1C0;    // TickHandler::Invoke
constexpr uint32_t kRunLoopApplyRequest = 0x8209A6C8;  // RunLoop::ApplyRequest

// An event for the run loop's listeners (slot 7 takes its address).
void SendRunLoopEvent(Guest& g, RunLoop* loop, uint32_t event) {
  guest::StackFrame frame(g.ctx, 208);
  *At<u32_be>(frame.Local(80)) = event;
  g.CallVirtual(loop, RunLoop::kSendEventSlot, frame.Local(80));
}

// App::Run: passes until no tick handler is left.
uint32_t RunApp(Guest& g, RunLoop* loop, uint32_t framework_address) {
  void* framework = At<void>(framework_address);
  if ((g.CallVirtual(framework, kFrameworkInitSlot, loop) & 0xFF) == 0) {
    return 0;
  }
  g.CallVirtual(framework, kFrameworkStartSlot, loop);
  const Functor invoke{kTickHandlerInvoke, AddressOf(loop)};
  const Functor apply{kRunLoopApplyRequest, AddressOf(loop)};
  do {
    HandlerMapIterator first;
    first.map = &loop->tick_handlers;
    first.node = loop->tick_handlers.head->left;
    ForEachTickHandler(g, first, loop->tick_handlers.head, invoke);
    ForEachRequest(g, loop->requests.first.address, loop->requests.last.address, apply);
    Clear(&loop->requests);
    if ((g.CallVirtual(framework, kFrameworkQuitSlot) & 0xFF) != 0) {
      SendRunLoopEvent(g, loop, 1);
    } else if ((g.CallVirtual(framework, kFrameworkRestartSlot) & 0xFF) != 0) {
      SendRunLoopEvent(g, loop, 0);
      g.CallVirtual(framework, kFrameworkStartSlot, loop);
    }
  } while (loop->tick_handlers.size != 0);
  g.CallVirtual(framework, kFrameworkShutDownSlot, loop);
  return 0;
}

void ConstructRunLoop(Guest& g, RunLoop* loop) {
  loop->vtable = RunLoop::kVtable;
  ConstructMap(g, &loop->tick_handlers);
  ConstructMap(g, &loop->listeners);
  loop->requests.first = nullptr;
  loop->requests.last = nullptr;
  loop->requests.end = nullptr;
  for (uint8_t& byte : loop->unknown_48) {
    byte = 0;
  }
}

// RunFramework
uint32_t RunFramework(Guest& g, uint32_t framework) {
  guest::StackFrame frame(g.ctx, 160);
  RunLoop* loop = At<RunLoop>(frame.Local(80));
  ConstructRunLoop(g, loop);
  const uint32_t result = RunApp(g, loop, framework);
  g.Call(sub_8209A870, loop);  // RunLoop::~RunLoop
  return result;
}

// --- The framework ---

// The framework's interfaces' vtables, in order.
constexpr uint32_t kFrameworkVtables[16] = {
    0x82000B94, 0x82000B90, 0x82000B88, 0x82000B84, 0x82000B80, 0x82000B74,
    0x82000B50, 0x82000B3C, 0x82000B2C, 0x82000B00, 0x82000AF8, 0x82000AF0,
    0x82000AE8, 0x82000AD8, 0x82000AD0, 0x82000ACC,
};

// main's framework. Each factory is given one of its interfaces; the services'
// words are the interfaces their factories answer.
struct Framework {
  u32_be interfaces[16];  // Vtables.
  ptr<RunLoop> run_loop;
  u32_be worker_pool;
  u32_be worker_pool_2;
  u32_be frame_driver;
  u32_be scene;
  u32_be frame_start;
  u32_be input;
  u32_be debug_text;
  u32_be unknown_96[3];
  u32_be graphics;
  u32_be pool_maker;
  u32_be pool_maker_2;
  u32_be app;  // The app's interface (app + 20).
  u32_be save_devices;
  u32_be users;
  uint8_t unknown_132;
  uint8_t flag_133;  // Cleared by Framework::OnTick each pass.
  uint8_t stopped;   // Set by Framework::OnTick once the app stops running.
  uint8_t unknown_135;

  uint32_t InterfaceAt(uint32_t offset) { return AddressOf(this) + offset; }
};
GUEST_SIZE(Framework, 136);
GUEST_OFFSET(Framework, run_loop, 64);
GUEST_OFFSET(Framework, frame_start, 84);
GUEST_OFFSET(Framework, input, 88);
GUEST_OFFSET(Framework, graphics, 108);
GUEST_OFFSET(Framework, app, 120);
GUEST_OFFSET(Framework, users, 128);
GUEST_OFFSET(Framework, flag_133, 133);

void ConstructFramework(Framework* framework) {
  for (int i = 0; i < 16; i++) {
    framework->interfaces[i] = kFrameworkVtables[i];
  }
  framework->run_loop = nullptr;
  framework->frame_driver = 0;
  framework->scene = 0;
  framework->worker_pool = 0;
  framework->worker_pool_2 = 0;
  framework->input = 0;
  framework->debug_text = 0;
  for (u32_be& word : framework->unknown_96) {
    word = 0;
  }
  framework->save_devices = 0;
  framework->users = 0;
  framework->unknown_132 = 0;
  framework->flag_133 = 0;
  framework->stopped = 0;
}

// Framework::Create
void CreateFramework(Guest& g, u32_be* holder) {
  Framework* framework = At<Framework>(OperatorNew(g, sizeof(Framework)));
  if (framework != nullptr) {
    ConstructFramework(framework);
  }
  *holder = AddressOf(framework);
}

// What the framework hands its services' factories.
struct ServiceSetUp {
  ptr<RunLoop> run_loop;
  u32_be interface;  // One of the framework's.
};
GUEST_SIZE(ServiceSetUp, 8);

struct UsersSetUp {
  ServiceSetUp service;
  u32_be unknown_8;
  u32_be unknown_12;
};
GUEST_SIZE(UsersSetUp, 16);

struct SaveDevicesSetUp {
  ServiceSetUp service;
  u32_be unknown_8;
  u32_be unknown_12;
};
GUEST_SIZE(SaveDevicesSetUp, 16);

// A worker pool: two settings and a table of thread word pairs.
struct WorkerPoolSetUp {
  ServiceSetUp service;
  u32_be unknown_8;
  u32_be unknown_12;
  u32_be threads;
  u32_be thread_count;
};
GUEST_SIZE(WorkerPoolSetUp, 24);

struct DebugTextSetUp {
  u32_be interface;
  u32_be worker_pool;
};
GUEST_SIZE(DebugTextSetUp, 8);

// The two pools' thread tables.
struct ThreadTables {
  u32_be first[2];
  uint8_t unknown_8[16];
  u32_be second[4];
};

// Framework::Init's set-up blocks, where the original keeps them on its frame.
struct InitFrame {
  uint8_t linkage[80];
  u32_be key;
  uint8_t unknown_84[4];
  ServiceSetUp app;
  ServiceSetUp scene;
  DebugTextSetUp debug_text;
  ServiceSetUp frame_start;
  ServiceSetUp graphics;
  ServiceSetUp frame_driver;
  u32_be pool_threads[2];
  UsersSetUp users;
  u32_be pool_2_threads[4];
  SaveDevicesSetUp save_devices;
  WorkerPoolSetUp pool_2;
  uint8_t unknown_216[8];
  WorkerPoolSetUp pool;
  uint8_t unknown_248[8];
  MemberDelegate on_tick;
  ServiceSetUp input;
  uint8_t unknown_280[72];
};
GUEST_SIZE(InitFrame, 352);
GUEST_OFFSET(InitFrame, app, 88);
GUEST_OFFSET(InitFrame, scene, 96);
GUEST_OFFSET(InitFrame, debug_text, 104);
GUEST_OFFSET(InitFrame, frame_start, 112);
GUEST_OFFSET(InitFrame, graphics, 120);
GUEST_OFFSET(InitFrame, frame_driver, 128);
GUEST_OFFSET(InitFrame, pool_threads, 136);
GUEST_OFFSET(InitFrame, users, 144);
GUEST_OFFSET(InitFrame, pool_2_threads, 160);
GUEST_OFFSET(InitFrame, save_devices, 176);
GUEST_OFFSET(InitFrame, pool_2, 192);
GUEST_OFFSET(InitFrame, pool, 224);
GUEST_OFFSET(InitFrame, on_tick, 256);
GUEST_OFFSET(InitFrame, input, 272);

// Globals the pool makers are kept in too.
constexpr uint32_t kPoolMaker = 0x8296DD70;
constexpr uint32_t kPoolMaker2 = 0x8296DD74;

constexpr uint32_t kFrameworkOnTick = 0x82090358;
constexpr uint32_t kFrameworkTickKey = 7;

// --- The factories ---

// 0 when there's no memory.
uint32_t NewAndConstruct(Guest& g, uint32_t bytes, Guest::Function* construct,
                         uint32_t set_up) {
  const uint32_t object = OperatorNew(g, bytes);
  if (object == 0) {
    return 0;
  }
  return g.Call(construct, object, set_up);
}

// The interface `offset` bytes into the object, or 0.
uint32_t InterfaceOf(uint32_t object, uint32_t offset) {
  return object != 0 ? object + offset : 0;
}

uint32_t CreateUsers(Guest& g, uint32_t set_up) {
  return NewAndConstruct(g, 256, sub_82099FE0, set_up);  // Users::Users
}

uint32_t CreateSaveDevices(Guest& g, uint32_t set_up, uint32_t setting) {
  const uint32_t object = OperatorNew(g, 116);
  if (object == 0) {
    return 0;
  }
  return g.Call(sub_820A6388, object, set_up, setting);  // SaveDevices::SaveDevices
}

uint32_t CreateWorkerPool(Guest& g, uint32_t set_up) {
  return InterfaceOf(NewAndConstruct(g, 296, sub_820954C0, set_up), 8);  // WorkerPool::WorkerPool
}

uint32_t CreateFrameDriver(Guest& g, uint32_t set_up) {
  return InterfaceOf(NewAndConstruct(g, 400, sub_82093280, set_up), 20);  // FrameDriver::Init
}

uint32_t CreateScene(Guest& g, uint32_t set_up) {
  return NewAndConstruct(g, 80, sub_82098FC0, set_up);  // Scene::Scene
}

// The debug text, kept at [0x8265CD60]. Its job for the worker pool is its
// draw (sub_82090E00), called through a delegate.
struct DebugText {
  static constexpr uint32_t kVtable = 0x82000BD8;
  static constexpr uint32_t kDraw = 0x82090E00;

  u32_be vtable;
  u32_be interface;
  game::app::PoolJob job;
  game::app::Delegate call;
  uint8_t unknown_44[4];
  u32_be unknown_48;
};
GUEST_SIZE(DebugText, 52);
GUEST_OFFSET(DebugText, job, 8);
GUEST_OFFSET(DebugText, call, 32);
constexpr uint32_t kDebugTextInstance = 0x8265CD60;

// DebugText::DebugText (sub_82090F78): hands its job to the worker pool
// (slot 1, AddJob, with 1).
void ConstructDebugText(Guest& g, DebugText* text, const DebugTextSetUp* set_up) {
  constexpr uint32_t kAddJobSlot = 1;
  text->vtable = DebugText::kVtable;
  text->interface = set_up->interface;
  text->job.vtable = game::app::PoolJob::kVtable;
  text->job.second_vtable = game::app::PoolJob::kSecondVtable;
  text->job.unknown_8 = 0;
  text->job.state = 0;
  text->job.unknown_16 = 0;
  text->job.unknown_17 = 1;
  text->job.unknown_18 = 0;
  text->job.result = 0;  // The game copies an unwritten frame word; the job's slot 1 sets it.
  text->call.vtable = game::app::Delegate::kVtable;
  text->call.object = AddressOf(text);
  text->call.function = DebugText::kDraw;
  text->unknown_48 = 0;
  *At<u32_be>(kDebugTextInstance) = AddressOf(text);
  g.CallVirtual(At<void>(set_up->worker_pool), kAddJobSlot, &text->job, 1u);
}

uint32_t CreateDebugText(Guest& g, uint32_t set_up) {
  const uint32_t object = OperatorNew(g, uint32_t(sizeof(DebugText)));
  if (object == 0) {
    return 0;
  }
  ConstructDebugText(g, At<DebugText>(object), At<DebugTextSetUp>(set_up));
  return object;
}

uint32_t CreateApp(Guest& g, uint32_t set_up) {
  App* app = At<App>(OperatorNew(g, sizeof(App)));
  if (app == nullptr) {
    return 0;
  }
  game::app::ConstructApp(g, app, set_up);
  return app->Interface();
}

// The frame start: the first tick handler (key 4) and a listener (key 2).
struct FrameStart {
  static constexpr uint32_t kVtable = 0x82000D84;
  static constexpr uint32_t kTickKey = 4;
  static constexpr uint32_t kListenerKey = 2;
  static constexpr uint32_t kOnTickThunk = 0x82096818;    // Its slot 0.
  static constexpr uint32_t kOnEventThunk = 0x82096828;   // Its slot 1.

  u32_be vtable;
  u32_be debug_text_interface;  // The framework's +40 interface.
};
GUEST_SIZE(FrameStart, 8);

// FrameStart::FrameStart: the delegates are on the stack; the run loop
// copies them.
void ConstructFrameStart(Guest& g, FrameStart* start, ServiceSetUp* set_up) {
  guest::StackFrame frame(g.ctx, 144);
  u32_be* key = At<u32_be>(frame.Local(80));
  Delegate* tick = At<Delegate>(frame.Local(88));
  Delegate* listener = At<Delegate>(frame.Local(104));
  tick->object = AddressOf(start);
  start->vtable = FrameStart::kVtable;
  *key = FrameStart::kTickKey;
  tick->vtable = Delegate::kVtable;
  tick->function = FrameStart::kOnTickThunk;
  start->debug_text_interface = set_up->interface;
  g.CallVirtual(set_up->run_loop.get(), RunLoop::kAddTickHandlerSlot, key, tick);
  listener->object = AddressOf(start);
  tick->vtable = Delegate::kBaseVtable;  // The first delegate's destructor.
  listener->vtable = Delegate::kVtable;
  listener->function = FrameStart::kOnEventThunk;
  *key = FrameStart::kListenerKey;
  g.CallVirtual(set_up->run_loop.get(), RunLoop::kAddListenerSlot, key, listener);
}

// FrameStart::OnTick: resets the debug text position, then runs the
// deferred frees.
void FrameStartOnTick(Guest& g, FrameStart* start) {
  constexpr uint32_t kGetDebugTextSlot = 1;
  constexpr uint32_t kSetPositionSlot = 2;
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t debug_text =
      g.CallVirtual(At<void>(start->debug_text_interface), kGetDebugTextSlot);
  u32_be* y = At<u32_be>(frame.Local(80));
  u32_be* x = At<u32_be>(frame.Local(84));
  *y = 64;
  *x = 64;
  g.CallVirtual(At<void>(debug_text), kSetPositionSlot, x, y);
  g.Call(sub_82573DD8);  // The deferred frees
}

// `pool`: what its interface's slot 1 answers.
struct PoolMaker {
  static constexpr uint32_t kVtable = 0x820027F8;
  static constexpr uint32_t kVtable2 = 0x82002800;

  u32_be vtable;
  u32_be pool;
};
GUEST_SIZE(PoolMaker, 8);

void ConstructPoolMaker(Guest& g, PoolMaker* maker, uint32_t vtable, uint32_t interface) {
  constexpr uint32_t kGetPoolSlot = 1;
  maker->vtable = vtable;
  maker->pool = g.CallVirtual(At<void>(interface), kGetPoolSlot);
}

uint32_t NewPoolMaker(Guest& g, uint32_t vtable, uint32_t interface) {
  PoolMaker* maker = At<PoolMaker>(OperatorNew(g, sizeof(PoolMaker)));
  if (maker == nullptr) {
    return 0;
  }
  ConstructPoolMaker(g, maker, vtable, interface);
  return AddressOf(maker);
}

// Framework::Init (slot 1): makes the services, then adds Framework::OnTick
// as tick handler 7.
uint32_t InitFramework(Guest& g, Framework* framework, RunLoop* loop) {
  guest::StackFrame stack(g.ctx, 352);
  InitFrame* frame = At<InitFrame>(stack.Local(0));
  framework->run_loop = loop;

  frame->users.service = {loop, framework->InterfaceAt(60)};
  frame->users.unknown_8 = 0;
  frame->users.unknown_12 = 0;
  framework->users = CreateUsers(g, AddressOf(&frame->users));

  frame->save_devices.service = {loop, framework->InterfaceAt(56)};
  frame->save_devices.unknown_8 = 1;
  frame->save_devices.unknown_12 = 1;
  framework->save_devices = CreateSaveDevices(g, AddressOf(&frame->save_devices), 100);

  frame->pool_threads[0] = 2;
  frame->pool_threads[1] = 2;
  frame->pool.service = {loop, framework->InterfaceAt(12)};
  frame->pool.unknown_8 = 13;
  frame->pool.unknown_12 = 4;
  frame->pool.threads = AddressOf(frame->pool_threads);
  frame->pool.thread_count = 1;
  framework->worker_pool = CreateWorkerPool(g, AddressOf(&frame->pool));

  frame->pool_2_threads[0] = 3;
  frame->pool_2_threads[1] = 2;
  frame->pool_2_threads[2] = 5;
  frame->pool_2_threads[3] = 2;
  frame->pool_2.service = {loop, framework->InterfaceAt(12)};
  frame->pool_2.unknown_8 = 12;
  frame->pool_2.unknown_12 = 3;
  frame->pool_2.threads = AddressOf(frame->pool_2_threads);
  frame->pool_2.thread_count = 2;
  framework->worker_pool_2 = CreateWorkerPool(g, AddressOf(&frame->pool_2));

  frame->frame_driver = {loop, framework->InterfaceAt(4)};
  framework->frame_driver = CreateFrameDriver(g, AddressOf(&frame->frame_driver));

  frame->frame_start = {loop, framework->InterfaceAt(40)};
  FrameStart* start = At<FrameStart>(OperatorNew(g, sizeof(FrameStart)));
  if (start != nullptr) {
    ConstructFrameStart(g, start, &frame->frame_start);
  }
  framework->frame_start = AddressOf(start);

  frame->scene = {loop, framework->InterfaceAt(8)};
  framework->scene = CreateScene(g, AddressOf(&frame->scene));

  frame->input = {loop, framework->InterfaceAt(16)};
  framework->input = g.Call(sub_820999F8, &frame->input);  // Input::Create

  frame->debug_text.interface = framework->InterfaceAt(20);
  frame->debug_text.worker_pool = framework->worker_pool;
  framework->debug_text = CreateDebugText(g, AddressOf(&frame->debug_text));

  frame->graphics = {loop, framework->InterfaceAt(52)};
  framework->graphics = NewAndConstruct(g, 44, sub_82098B60, AddressOf(&frame->graphics));

  framework->pool_maker = NewPoolMaker(g, PoolMaker::kVtable2, framework->InterfaceAt(44));
  framework->pool_maker_2 = NewPoolMaker(g, PoolMaker::kVtable, framework->InterfaceAt(48));
  *At<u32_be>(kPoolMaker) = framework->pool_maker;
  *At<u32_be>(kPoolMaker2) = framework->pool_maker_2;

  frame->app = {loop, framework->InterfaceAt(36)};
  framework->app = CreateApp(g, AddressOf(&frame->app));

  frame->on_tick.vtable = MemberDelegate::kVtable;
  frame->on_tick.object = AddressOf(framework);
  frame->on_tick.function = kFrameworkOnTick;
  frame->on_tick.adjustment = 0;
  frame->key = kFrameworkTickKey;
  g.CallVirtual(loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_tick);
  return 1;
}

// Framework::OnTick (tick handler 7): removes itself once the app stops.
void FrameworkOnTick(Guest& g, Framework* framework, RunLoop* loop) {
  constexpr uint32_t kInputProcessorSlot = 1;
  constexpr uint32_t kAppIsRunningSlot = 11;
  guest::StackFrame frame(g.ctx, 128);
  u32_be* word = At<u32_be>(frame.Local(80));
  *word = 0;
  g.CallVirtual(At<void>(framework->input), kInputProcessorSlot, word);
  framework->flag_133 = 0;
  if ((g.CallVirtual(At<void>(framework->app), kAppIsRunningSlot) & 0xFF) != 0) {
    return;
  }
  *word = kFrameworkTickKey;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, word);
  framework->stopped = 1;
}

// The framework holder's destructor (sub_820903E0)
uint32_t DestroyFrameworkHolder(Guest& g, const u32_be* holder) {
  constexpr uint32_t kDeleteSlot = 0;
  if (*holder == 0) {
    return 0;
  }
  return g.CallVirtual(At<void>(*holder), kDeleteSlot, 1u);
}

// main: the delete is never reached; closing the window ends the game.
uint32_t Main(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* holder = At<u32_be>(frame.Local(80));
  CreateFramework(g, holder);
  const uint32_t result = RunFramework(g, *holder);
  DestroyFrameworkHolder(g, holder);
  return result;
}

}  // namespace

// --- Shared with app_states.cpp (game/app.h) ---

namespace game::app {

HandlerNode* ConstructHandlerMap(Guest& g, HandlerMap* map) { return ConstructMap(g, map); }

// HandlerMap::ForEach: key and delegate in one register, in key order.
void HandlerMapForEach(Guest& g, HandlerMapIterator it, HandlerNode* last,
                       const MemberFunctor& functor) {
  while (it.node.get() != last) {
    HandlerNode* node = it.node;
    const uint64_t entry = uint64_t(node->key) << 32 | node->delegate.address;
    g.CallAddress(functor.function, functor.This(), entry);
    Increment(it);
  }
}

// HandlerMap::Insert: std::map::insert, keys compared unsigned.
HandlerMapInsertResult HandlerMapInsert(Guest& g, HandlerMap* map, uint32_t key,
                                        uint32_t delegate) {
  HandlerNode* parent = map->head;
  bool add_left = true;
  for (HandlerNode* node = map->head->parent; !node->is_head;) {
    parent = node;
    add_left = key < node->key;
    node = add_left ? node->left : node->right;
  }
  HandlerMapIterator it;
  it.map = map;
  it.node = parent;
  HandlerMapInsertResult result{};
  if (add_left) {
    if (parent == map->head->left.get()) {
      result.where = InsertNode(g, map, true, parent, key, delegate);
      result.inserted = 1;
      return result;
    }
    Decrement(it);
  }
  if (it.node->key < key) {
    result.where = InsertNode(g, map, add_left, parent, key, delegate);
    result.inserted = 1;
    return result;
  }
  result.where = it;
  result.inserted = 0;
  return result;
}

void RequestsPushBack(Guest& g, RequestVector* requests, const Request& request) {
  PushBack(g, requests, request);
}

void RequestsClear(RequestVector* requests) { Clear(requests); }

void MessagesPushBack(Guest& g, MessageVector* messages, uint32_t message) {
  PushBack(g, messages, u32_be(message));
}

void MessagesClear(MessageVector* messages) { Clear(messages); }

}  // namespace game::app

using game::app::HandlerMapForEach;
using game::app::HandlerMapInsert;

// --- Adapters ---

// main: recompiled xstart calls it.
extern "C" REX_FUNC(sub_82090108) {
  SBX_FRAMEWORK_FALLBACK(sub_82090108)
  ctx.r3.u64 = Main(g);
}

// The framework holder's destructor
extern "C" REX_FUNC(sub_820903E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820903E0)
  ctx.r3.u64 = DestroyFrameworkHolder(g, guest::At<u32_be>(ctx.r3.u32));
}

// std::copy_backward of requests: r5 where the copies end.
extern "C" REX_FUNC(sub_82091E28) {
  SBX_FRAMEWORK_FALLBACK(sub_82091E28)
  ctx.r3.u64 = CopyRequestsBackward(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Framework::Start (slot 2)
extern "C" REX_FUNC(sub_82090340) {
  SBX_FRAMEWORK_FALLBACK(sub_82090340)
  constexpr uint32_t kAppStartSlot = 9;
  g.CallVirtual(At<void>(At<Framework>(ctx.r3.u32)->app), kAppStartSlot);
}

// Framework::OnTick: r4 the run loop.
extern "C" REX_FUNC(sub_82090358) {
  SBX_FRAMEWORK_FALLBACK(sub_82090358)
  FrameworkOnTick(g, At<Framework>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32));
}

// RunFrameworkAt: r3 the holder.
extern "C" REX_FUNC(sub_82090408) {
  SBX_FRAMEWORK_FALLBACK(sub_82090408)
  ctx.r3.u64 = RunFramework(g, *At<u32_be>(ctx.r3.u32));
}

// Framework::Framework
extern "C" REX_FUNC(sub_82090500) {
  SBX_FRAMEWORK_FALLBACK(sub_82090500)
  ConstructFramework(At<Framework>(ctx.r3.u32));
}

// Framework::Create: r3 the holder.
extern "C" REX_FUNC(sub_82090A88) {
  SBX_FRAMEWORK_FALLBACK(sub_82090A88)
  const uint32_t holder = ctx.r3.u32;
  CreateFramework(g, At<u32_be>(holder));
  ctx.r3.u64 = holder;
}

// Framework::Init (slot 1): r4 the run loop.
extern "C" REX_FUNC(sub_82090B48) {
  SBX_FRAMEWORK_FALLBACK(sub_82090B48)
  ctx.r3.u64 = InitFramework(g, At<Framework>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32));
}

// DebugText::SetPosition (slot 2): r4, r5 the x and y words' addresses.
// Leaves r3, r4 and r11 as the original does; callers may read them.
extern "C" REX_FUNC(sub_82091120) {
  SBX_FRAMEWORK_FALLBACK(sub_82091120)
  const uint32_t x = *At<u32_be>(ctx.r4.u32);
  const uint32_t y = *At<u32_be>(ctx.r5.u32);
  SetDebugFontPosition(x, y);
  ctx.r3.u64 = x;
  ctx.r4.u64 = y;
  ctx.r11.u64 = kDebugFontPosition;
}

// DebugFont::SetPosition: r3, r4 x, y.
extern "C" REX_FUNC(sub_82571988) {
  SBX_FRAMEWORK_FALLBACK(sub_82571988)
  SetDebugFontPosition(ctx.r3.u32, ctx.r4.u32);
  ctx.r11.u64 = kDebugFontPosition;
}

// The factories: r3 the set-up block.
// DebugText::DebugText: r4 its set-up.
extern "C" REX_FUNC(sub_82090F78) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F78)
  const uint32_t text = ctx.r3.u32;
  ConstructDebugText(g, At<DebugText>(text), At<DebugTextSetUp>(ctx.r4.u32));
  ctx.r3.u64 = text;
}

extern "C" REX_FUNC(sub_82091230) {  // DebugText::Create
  SBX_FRAMEWORK_FALLBACK(sub_82091230)
  ctx.r3.u64 = CreateDebugText(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_820934C8) {  // FrameDriver::Create
  SBX_FRAMEWORK_FALLBACK(sub_820934C8)
  ctx.r3.u64 = CreateFrameDriver(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_82095BC0) {  // WorkerPool::Create
  SBX_FRAMEWORK_FALLBACK(sub_82095BC0)
  ctx.r3.u64 = CreateWorkerPool(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_82099198) {  // Scene::Create
  SBX_FRAMEWORK_FALLBACK(sub_82099198)
  ctx.r3.u64 = CreateScene(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_8209A130) {  // Users::Create
  SBX_FRAMEWORK_FALLBACK(sub_8209A130)
  ctx.r3.u64 = CreateUsers(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_820A65F0) {  // SaveDevices::Create: r4 a setting.
  SBX_FRAMEWORK_FALLBACK(sub_820A65F0)
  ctx.r3.u64 = CreateSaveDevices(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_820950E0) {  // App::Create
  SBX_FRAMEWORK_FALLBACK(sub_820950E0)
  ctx.r3.u64 = CreateApp(g, ctx.r3.u32);
}

// FrameStart::OnTick (slot 0)
extern "C" REX_FUNC(sub_82093520) {
  SBX_FRAMEWORK_FALLBACK(sub_82093520)
  FrameStartOnTick(g, At<FrameStart>(ctx.r3.u32));
}

// FrameStart::FrameStart: r4 the set-up block.
extern "C" REX_FUNC(sub_82093638) {
  SBX_FRAMEWORK_FALLBACK(sub_82093638)
  FrameStart* start = At<FrameStart>(ctx.r3.u32);
  ConstructFrameStart(g, start, At<ServiceSetUp>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(start);
}

// The frame start's delegates' targets: slot 0 or 1, other registers passed
// on.
extern "C" REX_FUNC(sub_82096818) {
  SBX_FRAMEWORK_FALLBACK(sub_82096818)
  g.CallVirtual(At<void>(ctx.r3.u32), 0);
}

extern "C" REX_FUNC(sub_82096828) {
  SBX_FRAMEWORK_FALLBACK(sub_82096828)
  g.CallVirtual(At<void>(ctx.r3.u32), 1);
}

// The pool makers' constructors: r4 a framework interface.
extern "C" REX_FUNC(sub_820AC800) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC800)
  PoolMaker* maker = At<PoolMaker>(ctx.r3.u32);
  ConstructPoolMaker(g, maker, PoolMaker::kVtable, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(maker);
}

extern "C" REX_FUNC(sub_820AC8B0) {  // PoolMaker::PoolMaker
  SBX_FRAMEWORK_FALLBACK(sub_820AC8B0)
  PoolMaker* maker = At<PoolMaker>(ctx.r3.u32);
  ConstructPoolMaker(g, maker, PoolMaker::kVtable2, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(maker);
}

// --- The run loop ---

// RunLoop::RunLoop
extern "C" REX_FUNC(sub_8209AAC0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AAC0)
  RunLoop* loop = At<RunLoop>(ctx.r3.u32);
  ConstructRunLoop(g, loop);
  ctx.r3.u64 = AddressOf(loop);
}

// RunFramework
extern "C" REX_FUNC(sub_8209ACB8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209ACB8)
  ctx.r3.u64 = RunFramework(g, ctx.r3.u32);
}

// App::Run: r4 the framework.
extern "C" REX_FUNC(sub_8209A8F0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A8F0)
  ctx.r3.u64 = RunApp(g, At<RunLoop>(ctx.r3.u32), ctx.r4.u32);
}

// TickHandler::Invoke (sub_8209A1C0): r4 the key and delegate. Called from
// the frame state diff's wrapper.
void hooks::NativeFramework_TickHandlerInvoke(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8209A1C0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t loop = ctx.r3.u32;
  g.CallVirtual(At<void>(Element(ctx.r4)), Delegate::kInvokeSlot, loop);
}

// ForEachTickHandler: r3 the result, r4 / r5 the range, r6 the functor
// (function, object).
extern "C" REX_FUNC(sub_8209A400) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A400)
  const uint32_t result = ctx.r3.u32;
  const uint64_t functor_word = ctx.r6.u64;
  HandlerMapIterator first;
  first.map.address = uint32_t(ctx.r4.u64 >> 32);
  first.node.address = Element(ctx.r4);
  const Functor functor{uint32_t(functor_word >> 32), uint32_t(functor_word)};
  ForEachTickHandler(g, first, At<HandlerNode>(Element(ctx.r5)), functor);
  *At<guest::be<uint64_t>>(result) = functor_word;
  ctx.r3.u64 = result;
}

// ForEachRequest: r3 the result, r4 / r5 the range (vector iterators), r6
// the functor.
extern "C" REX_FUNC(sub_8209A530) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A530)
  const uint32_t result = ctx.r3.u32;
  const uint64_t functor_word = ctx.r6.u64;
  const Functor functor{uint32_t(functor_word >> 32), uint32_t(functor_word)};
  ForEachRequest(g, Element(ctx.r4), Element(ctx.r5), functor);
  *At<guest::be<uint64_t>>(result) = functor_word;
  ctx.r3.u64 = result;
}

// RunLoop::ApplyRequest: r4 the type and key, r5 the delegate (high word).
extern "C" REX_FUNC(sub_8209A6C8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A6C8)
  ApplyRunLoopRequest(g, At<RunLoop>(ctx.r3.u32), uint32_t(ctx.r4.u64 >> 32), Element(ctx.r4),
                      uint32_t(ctx.r5.u64 >> 32));
}

// RunLoop::AddTickHandler and AddListener (slots 2 and 1): r4 the key's
// address, r5 the delegate.
extern "C" REX_FUNC(sub_8209AB78) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AB78)
  QueueAdd(g, At<RunLoop>(ctx.r3.u32), 0, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" REX_FUNC(sub_8209AC18) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AC18)
  QueueAdd(g, At<RunLoop>(ctx.r3.u32), 2, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

// --- The handler maps ---

// HandlerMap::AllocateNodes
extern "C" REX_FUNC(sub_8209A330) {
  REX_FUNC_PROLOGUE();
  if (!On() || !AllocationFits(ctx.r3.u32, sizeof(HandlerNode))) {
    __imp__sub_8209A330(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(AllocateNodes(g, ctx.r3.u32));
}

// HandlerMap::NewHead
extern "C" REX_FUNC(sub_8209A4D0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A4D0)
  ctx.r3.u64 = AddressOf(NewHead(g));
}

// HandlerMap::HandlerMap: returns its head.
extern "C" REX_FUNC(sub_8209A5F8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A5F8)
  ctx.r3.u64 = AddressOf(ConstructMap(g, At<HandlerMap>(ctx.r3.u32)));
}

// HandlerMap::NewNode: r4 left, r5 parent, r6 right, r7 the value's
// address, r8 the color.
extern "C" REX_FUNC(sub_82093A58) {
  SBX_FRAMEWORK_FALLBACK(sub_82093A58)
  const u32_be* value = At<u32_be>(ctx.r7.u32);
  ctx.r3.u64 = AddressOf(NewNode(g, At<HandlerNode>(ctx.r4.u32), At<HandlerNode>(ctx.r5.u32),
                                 At<HandlerNode>(ctx.r6.u32), value[0], value[1],
                                 uint8_t(ctx.r8.u32)));
}

// HandlerMap::Iterator::operator++ and operator--
extern "C" REX_FUNC(sub_8209A240) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A240)
  Increment(*At<HandlerMapIterator>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82091BE8) {
  SBX_FRAMEWORK_FALLBACK(sub_82091BE8)
  Decrement(*At<HandlerMapIterator>(ctx.r3.u32));
}

// HandlerMap::RotateRight and RotateLeft: r4 the node.
extern "C" REX_FUNC(sub_820938E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820938E0)
  RotateRight(At<HandlerMap>(ctx.r3.u32), At<HandlerNode>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_820939F0) {
  SBX_FRAMEWORK_FALLBACK(sub_820939F0)
  RotateLeft(At<HandlerMap>(ctx.r3.u32), At<HandlerNode>(ctx.r4.u32));
}

// HandlerMap::InsertNode: r3 the result, r4 the map, r5 low byte add on the
// left, r6 where, r7 the value's address. A full map throws (the original's
// path).
extern "C" REX_FUNC(sub_82092548) {
  REX_FUNC_PROLOGUE();
  HandlerMap* map = guest::At<HandlerMap>(ctx.r4.u32);
  if (!On() || map->size >= HandlerMap::kMaxSize) {
    __imp__sub_82092548(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t result = ctx.r3.u32;
  const u32_be* value = At<u32_be>(ctx.r7.u32);
  *At<HandlerMapIterator>(result) = InsertNode(g, map, (ctx.r5.u32 & 0xFF) != 0,
                                               At<HandlerNode>(ctx.r6.u32), value[0], value[1]);
  ctx.r3.u64 = result;
}

// HandlerMap::Insert: r3 the result, r4 the map, r5 the value's address.
extern "C" REX_FUNC(sub_82092888) {
  REX_FUNC_PROLOGUE();
  HandlerMap* map = guest::At<HandlerMap>(ctx.r4.u32);
  if (!On() || map->size >= HandlerMap::kMaxSize) {
    __imp__sub_82092888(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t result = ctx.r3.u32;
  const u32_be* value = At<u32_be>(ctx.r5.u32);
  const HandlerMapInsertResult inserted = HandlerMapInsert(g, map, value[0], value[1]);
  HandlerMapInsertResult* out = At<HandlerMapInsertResult>(result);
  out->where = inserted.where;
  out->inserted = inserted.inserted;
  ctx.r3.u64 = result;
}

// A member functor passed in two registers.
MemberFunctor FunctorFrom(const PPCRegister& high, const PPCRegister& low) {
  MemberFunctor functor;
  functor.function = uint32_t(high.u64 >> 32);
  functor.object = uint32_t(high.u64);
  functor.adjustment = uint32_t(low.u64 >> 32);
  functor.unused = uint32_t(low.u64);
  return functor;
}

// HandlerMap::ForEach: r3 the result, r4 / r5 the range, r6 / r7 the functor.
extern "C" REX_FUNC(sub_82091D48) {
  SBX_FRAMEWORK_FALLBACK(sub_82091D48)
  const uint32_t result = ctx.r3.u32;
  const MemberFunctor functor = FunctorFrom(ctx.r6, ctx.r7);
  HandlerMapIterator first;
  first.map.address = uint32_t(ctx.r4.u64 >> 32);
  first.node.address = Element(ctx.r4);
  HandlerMapForEach(g, first, At<HandlerNode>(Element(ctx.r5)), functor);
  *At<MemberFunctor>(result) = functor;
  ctx.r3.u64 = result;
}

// --- The request and message vectors ---

// Vector::InsertN: r4 where, r5 the count, r6 the value's address. A vector
// that would grow too long goes to the original.
template <typename T>
bool InsertNFits(Vector<T>* vector, uint32_t count) {
  return VectorLimits<T>::kMaxSize - Size(vector) >= count;
}

extern "C" REX_FUNC(sub_82092A08) {  // RequestVector::InsertN
  REX_FUNC_PROLOGUE();
  RequestVector* vector = guest::At<RequestVector>(ctx.r3.u32);
  if (!On() || !InsertNFits(vector, ctx.r5.u32)) {
    __imp__sub_82092A08(ctx, base);
    return;
  }
  Guest g(ctx, base);
  InsertN(g, vector, Element(ctx.r4), ctx.r5.u32, *At<Request>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_82093EE0) {  // MessageVector::InsertN
  REX_FUNC_PROLOGUE();
  MessageVector* vector = guest::At<MessageVector>(ctx.r3.u32);
  if (!On() || !InsertNFits(vector, ctx.r5.u32)) {
    __imp__sub_82093EE0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  InsertN(g, vector, Element(ctx.r4), ctx.r5.u32, *At<u32_be>(ctx.r6.u32));
}

// Vector::Insert: r3 the result, r4 the vector, r5 where, r6 the value's
// address.
extern "C" REX_FUNC(sub_82092F30) {  // RequestVector::Insert
  REX_FUNC_PROLOGUE();
  RequestVector* vector = guest::At<RequestVector>(ctx.r4.u32);
  if (!On() || !InsertNFits(vector, 1)) {
    __imp__sub_82092F30(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t result = ctx.r3.u32;
  *At<VectorIterator<Request>>(result) = Insert(g, vector, Element(ctx.r5), *At<Request>(ctx.r6.u32));
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_82094728) {  // MessageVector::Insert
  REX_FUNC_PROLOGUE();
  MessageVector* vector = guest::At<MessageVector>(ctx.r4.u32);
  if (!On() || !InsertNFits(vector, 1)) {
    __imp__sub_82094728(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t result = ctx.r3.u32;
  *At<VectorIterator<u32_be>>(result) = Insert(g, vector, Element(ctx.r5), *At<u32_be>(ctx.r6.u32));
  ctx.r3.u64 = result;
}

// Vector::PushBack: r4 the value's address.
template <typename T>
bool PushBackFits(Vector<T>* vector) {
  return (vector->first.address != 0 && Size(vector) < Capacity(vector)) || InsertNFits(vector, 1);
}

extern "C" REX_FUNC(sub_820930D0) {  // RequestVector::PushBack
  REX_FUNC_PROLOGUE();
  RequestVector* vector = guest::At<RequestVector>(ctx.r3.u32);
  if (!On() || !PushBackFits(vector)) {
    __imp__sub_820930D0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PushBack(g, vector, *At<Request>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82094B08) {  // MessageVector::PushBack
  REX_FUNC_PROLOGUE();
  MessageVector* vector = guest::At<MessageVector>(ctx.r3.u32);
  if (!On() || !PushBackFits(vector)) {
    __imp__sub_82094B08(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PushBack(g, vector, *At<u32_be>(ctx.r4.u32));
}

// Vector::Erase: r3 the result, r4 the vector, r5 / r6 the range.
extern "C" REX_FUNC(sub_82093D70) {  // RequestVector::Erase
  SBX_FRAMEWORK_FALLBACK(sub_82093D70)
  Erase(At<RequestVector>(ctx.r4.u32), Element(ctx.r5), Element(ctx.r6));
  *At<guest::be<uint64_t>>(ctx.r3.u32) = ctx.r5.u64;
}

extern "C" REX_FUNC(sub_82093CE8) {  // MessageVector::Erase
  SBX_FRAMEWORK_FALLBACK(sub_82093CE8)
  Erase(At<MessageVector>(ctx.r4.u32), Element(ctx.r5), Element(ctx.r6));
  *At<guest::be<uint64_t>>(ctx.r3.u32) = ctx.r5.u64;
}

// Vector::Clear
extern "C" REX_FUNC(sub_82093E78) {  // RequestVector::Clear
  SBX_FRAMEWORK_FALLBACK(sub_82093E78)
  Clear(At<RequestVector>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82093E10) {  // MessageVector::Clear
  SBX_FRAMEWORK_FALLBACK(sub_82093E10)
  Clear(At<MessageVector>(ctx.r3.u32));
}

// MessageVector::Allocate: an overflowing count throws (the original's path).
extern "C" REX_FUNC(sub_82118650) {
  REX_FUNC_PROLOGUE();
  if (!On() || !AllocationFits(ctx.r3.u32, sizeof(u32_be))) {
    __imp__sub_82118650(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AllocateMessages(g, ctx.r3.u32);
}
