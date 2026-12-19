// The C++ library's std::list of pointers, PtrList (--native_std_list), and
// the allocation and length checks the game's containers share. operator new
// and delete are still recompiled.

#include "base/settings.h"
#include "game/std_types.h"

SBX_SETTING_BOOL(native_std_list, true, "Overrides", "Runtime", "std::list of pointers.");

namespace {
using game::PtrListConstruct;

using game::PtrList;
using game::PtrListIterator;
using game::PtrListNode;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kMaxSize = 0x3FFFFFFF;
constexpr uint32_t kListTooLong = 0x82000D3C;  // "list<T> too long"

bool On() { return SBX_GET(native_std_list); }

void OperatorDelete(Guest& g, void* block) { g.Call(sub_8258C868, block); }

PtrListNode* NewNode(Guest& g) {
  return At<PtrListNode>(game::PtrListAllocateNodes(g, 1));
}

// PtrList::IncSize (sub_82099A40): a list that would pass the largest size
// raises the length error first, then grows anyway.
void IncreaseSize(Guest& g, PtrList* list, uint32_t count) {
  guest::StackFrame frame(g.ctx, 176);
  if (kMaxSize - list->size < count) {
    game::RaiseLogicError(g, frame, kListTooLong);
  }
  list->size += count;
}


// Inserts before `where`.
void Insert(Guest& g, PtrList* list, PtrListNode* where, uint32_t value) {
  PtrListNode* previous = where->previous;
  PtrListNode* node = NewNode(g);
  node->next = where;
  node->previous = previous;
  node->value = value;
  IncreaseSize(g, list, 1);
  where->previous = node;
  previous->next = node;
}

// The head is left alone. Returns the next node.
PtrListNode* Erase(Guest& g, PtrList* list, PtrListNode* node) {
  PtrListNode* next = node->next;
  if (node != list->head) {
    node->previous->next = node->next;
    node->next->previous = node->previous;
    OperatorDelete(g, node);
    --list->size;
  }
  return next;
}

}  // namespace

uint32_t game::AllocateArray(Guest& g, uint32_t count, uint32_t size) {
  guest::StackFrame frame(g.ctx, 112);
  if (count != 0 && 0xFFFFFFFFu / count < size) {
    // std::bad_alloc on the frame, raised (exception::_Raise), then dropped.
    u32_be* error = At<u32_be>(frame.Local(80));
    error[1] = 0;
    error[0] = 0x82000CDC;  // bad_alloc's vtable
    g.Call(sub_820912C8, error);
    error[0] = 0x82000CD0;  // exception's
  }
  return g.Call(sub_8258C000, count * size);  // operator new
}

void game::RaiseLogicError(Guest& g, const guest::StackFrame& frame, uint32_t message) {
  constexpr uint32_t kErrorVtable = 0x82000CF4;
  const uint32_t text = frame.Local(80);
  const uint32_t error = frame.Local(112);
  g.Call(sub_82091AD8, text, message);  // std::string::string
  g.Call(sub_82091A80, error, text);    // The error's constructor
  g.Call(sub_820912C8);                 // exception::_Raise, of the error the constructor returned
  *At<u32_be>(error) = kErrorVtable;
  g.Call(sub_820916C0, error);          // The error's destructor
  game::StringTidy(g, At<game::String>(text), true, 0);
}

uint32_t game::PtrListAllocateNodes(Guest& g, uint32_t count) {
  return AllocateArray(g, count, uint32_t(sizeof(PtrListNode)));
}

void game::PtrListInsert(Guest& g, PtrList* list, PtrListNode* where, uint32_t value) {
  Insert(g, list, where, value);
}

void game::PtrListRemove(Guest& g, PtrList* list, const guest::u32_be* value) {
  PtrListNode* head = list->head;
  PtrListNode* node = head->next;
  while (node != head) {
    node = node->value == *value ? Erase(g, list, node) : node->next.get();
  }
}

namespace game {

void PtrListConstruct(Guest& g, PtrList* list) {
  PtrListNode* head = NewNode(g);
  head->next = head;
  head->previous = head;
  list->head = head;
  list->size = 0;
}

}  // namespace game

// PtrList::AllocateNodes: r3 the count.
extern "C" REX_FUNC(sub_820993A8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820993A8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = game::PtrListAllocateNodes(g, ctx.r3.u32);
}

// PtrList::IncSize: r3 the list, r4 how many.
extern "C" REX_FUNC(sub_82099A40) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82099A40(ctx, base);
    return;
  }
  Guest g(ctx, base);
  IncreaseSize(g, At<PtrList>(ctx.r3.u32), ctx.r4.u32);
}

// PtrList::PtrList: r3 the list. Returns it.
extern "C" REX_FUNC(sub_82099420) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82099420(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PtrList* list = At<PtrList>(ctx.r3.u32);
  PtrListConstruct(g, list);
  ctx.r3.u64 = guest::AddressOf(list);
}

// PtrList::Insert: r3 the list, r4 the node to put it before, r5 the
// value's address.
extern "C" REX_FUNC(sub_82099AE0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82099AE0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  Insert(g, At<PtrList>(ctx.r3.u32), At<PtrListNode>(ctx.r4.u32),
         *At<guest::u32_be>(ctx.r5.u32));
}

// PtrList::Remove: r3 the list, r4 the value's address. The original's
// iterator checks, which trap only to log, are not kept.
extern "C" REX_FUNC(sub_82099548) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82099548(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::PtrListRemove(g, At<PtrList>(ctx.r3.u32), At<guest::u32_be>(ctx.r4.u32));
}

// PtrList::Erase: r3 the result iterator, r4 the list, r5 the iterator. The
// original's checks of the iterator (no list, or at its list's head) trap only
// to log and are not kept; the head is left alone either way.
extern "C" REX_FUNC(sub_82118970) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82118970(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PtrListIterator* result = At<PtrListIterator>(ctx.r3.u32);
  PtrList* list = At<PtrList>(ctx.r4.u32);
  PtrList* iterator_list = At<PtrList>(uint32_t(ctx.r5.u64 >> 32));
  PtrListNode* node = At<PtrListNode>(ctx.r5.u32);
  result->list = iterator_list;
  result->node = Erase(g, list, node);
  ctx.r3.u64 = guest::AddressOf(result);
}
