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
// PtrList::Erase (sub_82118970): `where`'s node erased (the head is left
// alone); `result` gets the iterator after it, and is returned.
PtrListIterator* PtrListErase(guest::Guest& g, PtrListIterator* result, PtrList* list,
                              PtrListIterator where);
// PtrList::Remove (sub_82099548): erases every match; *value is reread at
// each node.
void PtrListRemove(guest::Guest& g, PtrList* list, const guest::u32_be* value);

void StringTidy(guest::Guest& g, String* string, bool built, uint32_t keep);  // sub_820913F0

// The string's storage (std_string.cpp): allocator<char>::allocate
// (sub_82091378), string::_Copy (sub_82091520, a new block of `wanted` with
// the first `keep` bytes) and string::_Grow (sub_82091608, false when
// `wanted` is 0).
char* AllocateChars(guest::Guest& g, uint32_t count);
void StringReallocate(guest::Guest& g, String* string, uint32_t wanted, uint32_t keep);
bool StringGrow(guest::Guest& g, String* string, uint32_t wanted, bool trim);
// string::assign (sub_820917E8 `count` bytes of `other` from `at`, clipped;
// sub_820918D0 text) and append (sub_820A6F18). Return the string.
String* StringAssignFrom(guest::Guest& g, String* string, String* other, uint32_t at,
                         uint32_t count);
String* StringAssign(guest::Guest& g, String* string, const char* text, uint32_t count);
String* StringAppend(guest::Guest& g, String* string, const char* text, uint32_t count);
// The constructors: string() (sub_82578268), string(const char*)
// (sub_82091AD8, sub_82578A50) and string(other, at, count) (sub_825788C0).
// Return the string.
String* ConstructEmptyString(guest::Guest& g, String* string);
String* ConstructString(guest::Guest& g, String* string, const char* text);
String* ConstructStringFrom(guest::Guest& g, String* string, String* other, uint32_t at,
                            uint32_t count);
// string == text (sub_820A6DB8).
bool StringEquals(guest::Guest& g, String* string, const char* text);
// String::ReplaceAll (sub_82578908): `most` matches of `pattern` replaced (0
// all). Returns the text.
char* StringReplaceAll(guest::Guest& g, String* string, const char* pattern,
                       const char* replacement, uint32_t most);

// std::exception (vtable 0x82000CD0; 0x82000CDC for one that raises itself),
// logic_error with its message as a string (0x82000CE8), and the length and
// range errors over it (0x82000CF4). Slot 0 the deleting destructor, 1
// what(), 2 _Doraise.
struct Exception {
  static constexpr uint32_t kVtable = 0x82000CD0;
  static constexpr uint32_t kDoRaiseSlot = 2;

  u32_be vtable;
  u32_be what;  // "unknown exception" for logic_error.
};
GUEST_SIZE(Exception, 8);

struct LogicError {
  static constexpr uint32_t kVtable = 0x82000CE8;
  static constexpr uint32_t kRangeErrorVtable = 0x82000CF4;
  static constexpr uint32_t kUnknownMessage = 0x82000D04;  // "unknown exception"

  Exception base;
  String message;
};
GUEST_SIZE(LogicError, 36);
GUEST_OFFSET(LogicError, message, 8);

// exception::_Raise (sub_820912C8): the raise handler if one is set, then
// _Doraise, then thrown.
void RaiseException(guest::Guest& g, Exception* exception);
// The range error's constructor (sub_82091A80; returns the error) and
// logic_error's destructor (sub_820916C0).
LogicError* ConstructRangeError(guest::Guest& g, LogicError* error, String* message);
void DestroyLogicError(guest::Guest& g, LogicError* error);

// A locale facet: its vtable and reference count (-1: never freed).
struct LocaleFacet {
  u32_be vtable;
  u32_be references;
};
// std::locale::facet::_Decref (sub_82578180): the facet once nothing refers
// to it, else 0.
uint32_t FacetRelease(guest::Guest& g, LocaleFacet* facet);

void ArrayConstruct(guest::Guest& g, void* first, uint32_t size, int32_t count, uint32_t constructor);  // sub_82091278
void ArrayDestroy(guest::Guest& g, void* first, uint32_t size, int32_t count, uint32_t destructor);  // sub_820900C0
void PtrListConstruct(guest::Guest& g, PtrList* list);
// PtrList::AllocateNodes (sub_820993A8): room for `count` nodes.
uint32_t PtrListAllocateNodes(guest::Guest& g, uint32_t count);

// std::_Allocate: `count` elements of `size` bytes from operator new. Past the
// largest count it raises bad_alloc (on a record on its own frame), then
// allocates the wrapped size as the game's allocators do.
uint32_t AllocateArray(guest::Guest& g, uint32_t count, uint32_t size);
// The containers' length and range errors ("map/set<T> too long" and the
// like): a std::string of the C string `message` at frame +80, the error made
// from it at +112, raised, then destroyed with the string. The caller goes on
// after it as the game does. `frame` is the caller's, at its original size.
void RaiseLogicError(guest::Guest& g, const guest::StackFrame& frame, uint32_t message);

}  // namespace game
