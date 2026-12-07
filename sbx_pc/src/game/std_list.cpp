// The C++ library's std::list of pointers, PtrList (--native_std_list).
// operator new and delete are still recompiled. The error paths run the
// recompiled functions from the start.

#include "base/settings.h"
#include "game/std_types.h"

SBX_SETTING_BOOL(native_std_list, true, "Overrides", "Runtime", "std::list of pointers.");

namespace {

using game::PtrList;
using game::PtrListIterator;
using game::PtrListNode;
using guest::At;
using guest::Guest;

constexpr uint32_t kMaxSize = 0x3FFFFFFF;

bool On() { return SBX_GET(native_std_list); }

void* OperatorNew(Guest& g, uint32_t bytes) { return At<void>(g.Call(sub_8258C000, bytes)); }
void OperatorDelete(Guest& g, void* block) { g.Call(sub_8258C868, block); }

PtrListNode* NewNode(Guest& g) {
  return At<PtrListNode>(g.Call(sub_820993A8, 1u, 0u));  // PtrList::AllocateNodes
}

void IncreaseSize(Guest& g, PtrList* list, uint32_t count) {
  g.Call(sub_82099A40, list, count);  // PtrList::IncSize
}

void Construct(Guest& g, PtrList* list) {
  PtrListNode* head = NewNode(g);
  head->next = head;
  head->previous = head;
  list->head = head;
  list->size = 0;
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

// PtrList::AllocateNodes: r3 the count. Overflow takes the original's
// throwing path.
extern "C" REX_FUNC(sub_820993A8) {
  REX_FUNC_PROLOGUE();
  const uint32_t count = ctx.r3.u32;
  if (!On() || (count != 0 && 0xFFFFFFFFu / count < sizeof(PtrListNode))) {
    __imp__sub_820993A8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  OperatorNew(g, count * sizeof(PtrListNode));
}

// PtrList::IncSize: r3 the list, r4 how many. Overflow takes the original's
// throwing path.
extern "C" REX_FUNC(sub_82099A40) {
  REX_FUNC_PROLOGUE();
  Guest g(ctx, base);
  PtrList* list = At<PtrList>(ctx.r3.u32);
  const uint32_t count = ctx.r4.u32;
  if (!On() || kMaxSize - list->size < count) {
    __imp__sub_82099A40(ctx, base);
    return;
  }
  list->size += count;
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
  Construct(g, list);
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

// PtrList::Erase: r3 the result iterator, r4 the list, r5 the iterator. An
// iterator with no list, or at its list's head, takes the original's
// trapping path.
extern "C" REX_FUNC(sub_82118970) {
  REX_FUNC_PROLOGUE();
  Guest g(ctx, base);
  PtrListIterator* result = At<PtrListIterator>(ctx.r3.u32);
  PtrList* list = At<PtrList>(ctx.r4.u32);
  PtrList* iterator_list = At<PtrList>(uint32_t(ctx.r5.u64 >> 32));
  PtrListNode* node = At<PtrListNode>(ctx.r5.u32);
  if (!On() || iterator_list == nullptr || node == iterator_list->head) {
    __imp__sub_82118970(ctx, base);
    return;
  }
  result->list = iterator_list;
  result->node = Erase(g, list, node);
  ctx.r3.u64 = guest::AddressOf(result);
}
