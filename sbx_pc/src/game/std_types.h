// The C++ library's containers as the game instantiated them on its heap.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::u32_be;
using guest::ptr;

// std::string. Text under 16 bytes is in place, longer in a block of
// capacity + 1 bytes. Always 0-terminated.
struct String {
  static constexpr uint32_t kInPlaceBytes = 16;
  static constexpr uint32_t kMaxLength = 0xFFFFFFFE;

  u32_be allocator;  // Never read.
  union {
    char in_place[kInPlaceBytes];
    ptr<char> block;
  };
  u32_be length;
  u32_be capacity;  // 15 while the text is in place.

  bool HasBlock() const { return capacity >= kInPlaceBytes; }
  char* Text() { return HasBlock() ? block.get() : in_place; }

  bool Contains(const char* text) {
    return text >= Text() && text < Text() + length;
  }

  void SetLength(uint32_t new_length) {
    length = new_length;
    Text()[new_length] = 0;
  }
};
GUEST_SIZE(String, 28);
GUEST_OFFSET(String, length, 20);

struct PtrListNode {
  ptr<PtrListNode> next;
  ptr<PtrListNode> previous;
  u32_be value;
};
GUEST_SIZE(PtrListNode, 12);

// std::list<void*>: a ring through a valueless head node, which links to
// itself while empty.
struct PtrList {
  u32_be allocator;  // Never read.
  ptr<PtrListNode> head;
  u32_be size;
};
GUEST_SIZE(PtrList, 12);

// Passed in one register: list in the high word, node in the low.
struct PtrListIterator {
  ptr<PtrList> list;
  ptr<PtrListNode> node;
};
GUEST_SIZE(PtrListIterator, 8);

// PtrList::Insert (sub_82099AE0): before `where`.
void PtrListInsert(guest::Guest& g, PtrList* list, PtrListNode* where, uint32_t value);
// PtrList::Remove (sub_82099548): erases every match; *value is reread at
// each node.
void PtrListRemove(guest::Guest& g, PtrList* list, const guest::u32_be* value);

}  // namespace game
