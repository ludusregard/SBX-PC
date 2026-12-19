// The screen object's ring point trees (--native_screen_objects): the game's
// std::map<double, std::map<double, (u, v)>>, UvMap and its UvColumns, as red-black
// trees over the same nodes on the game's heap (types in screen_objects.h).
// operator new and delete are still recompiled.
//
// The library's error paths (a tree too long, erasing the head, a node count
// that overflows) build and raise an exception, then carry on as the game does.
// The checked iterators' traps only log and are not kept.

#include "game/screen_objects.h"

#include "base/settings.h"
#include "game/std_types.h"

#include <type_traits>

SBX_SETTING_DECLARE(bool, native_screen_objects);

namespace {

using game::kUvBlack;
using game::kUvRed;
using game::UvColumn;
using game::UvColumnNode;
using game::UvInsertResult;
using game::UvInsertion;
using game::UvIterator;
using game::UvMap;
using game::UvMapEntry;
using game::UvMapNode;
using game::UvPoint;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_screen_objects); }

void* OperatorNew(Guest& g, uint32_t bytes) { return At<void>(g.Call(sub_8258C000, bytes)); }
void OperatorDelete(Guest& g, void* block) { g.Call(sub_8258C868, block); }

// --- Moving through a tree ---

template <typename Node>
Node* Leftmost(Node* node) {
  while (!node->left->is_head) {
    node = node->left;
  }
  return node;
}

template <typename Node>
Node* Rightmost(Node* node) {
  while (!node->right->is_head) {
    node = node->right;
  }
  return node;
}

// The next node in order; the head steps nowhere.
template <typename Node>
Node* Next(Node* node) {
  if (node->is_head) {
    return node;
  }
  if (!node->right->is_head) {
    return Leftmost<Node>(node->right);
  }
  Node* parent = node->parent;
  while (!parent->is_head && node == parent->right) {
    node = parent;
    parent = parent->parent;
  }
  return parent;
}

// The previous node in order; the head steps to the last node, the first node
// to the head.
template <typename Node>
Node* Previous(Node* node) {
  if (node->is_head) {
    return node->right;
  }
  if (!node->left->is_head) {
    return Rightmost<Node>(node->left);
  }
  Node* parent = node->parent;
  while (!parent->is_head && node == parent->left) {
    node = parent;
    parent = parent->parent;
  }
  return node->is_head ? node : parent;
}

// The first node whose key isn't below `key`, or the head.
template <typename Tree>
typename Tree::Node* LowerBound(Tree* tree, double key) {
  using Node = typename Tree::Node;
  Node* found = tree->head;
  for (Node* node = found->parent; !node->is_head;) {
    if (node->value.key < key) {
      node = node->right;
    } else {
      found = node;
      node = node->left;
    }
  }
  return found;
}

template <typename Tree>
typename Tree::Node* Find(Tree* tree, double key) {
  auto* found = LowerBound(tree, key);
  return found == tree->head || key < found->value.key ? tree->head.get() : found;
}

// --- Rotations ---

template <typename Tree>
void RotateLeft(Tree* tree, typename Tree::Node* node) {
  auto* child = node->right.get();
  node->right = child->left;
  if (!child->left->is_head) {
    child->left->parent = node;
  }
  child->parent = node->parent;
  if (node == tree->head->parent) {
    tree->head->parent = child;
  } else if (node == node->parent->left) {
    node->parent->left = child;
  } else {
    node->parent->right = child;
  }
  child->left = node;
  node->parent = child;
}

template <typename Tree>
void RotateRight(Tree* tree, typename Tree::Node* node) {
  auto* child = node->left.get();
  node->left = child->right;
  if (!child->right->is_head) {
    child->right->parent = node;
  }
  child->parent = node->parent;
  if (node == tree->head->parent) {
    tree->head->parent = child;
  } else if (node == node->parent->right) {
    node->parent->right = child;
  } else {
    node->parent->left = child;
  }
  child->right = node;
  node->parent = child;
}

// --- Nodes ---

template <typename Node>
Node* AllocateNode(Guest& g) {
  return static_cast<Node*>(OperatorNew(g, sizeof(Node)));
}

// The head: black, its links 0 (the constructor points them at itself).
template <typename Node>
Node* NewHead(Guest& g) {
  Node* head = AllocateNode<Node>(g);
  head->left = nullptr;
  head->parent = nullptr;
  head->right = nullptr;
  head->color = kUvBlack;
  head->is_head = 0;
  return head;
}

// UvColumn::NewNode
UvColumnNode* NewColumnNode(Guest& g, UvColumnNode* left, UvColumnNode* parent,
                            UvColumnNode* right, const UvPoint* value, uint8_t color) {
  UvColumnNode* node = AllocateNode<UvColumnNode>(g);
  if (node == nullptr) {
    return nullptr;
  }
  node->left = left;
  node->parent = parent;
  node->right = right;
  node->value = *value;
  node->color = color;
  node->is_head = 0;
  return node;
}

// UvMap::ConstructNode: the value's column copied into the node.
void ConstructMapNode(Guest& g, UvMapNode* node, UvMapNode* left, UvMapNode* parent,
                      UvMapNode* right, const UvMapEntry* value, uint8_t color) {
  node->left = left;
  node->parent = parent;
  node->right = right;
  node->value.key = value->key;
  game::UvColumnConstruct(g, &node->value.column);
  game::UvColumnCopy(g, &node->value.column, &value->column);
  node->color = color;
  node->is_head = 0;
}

// A new red node under `parent`, its children the head.
UvColumnNode* NewLeaf(Guest& g, UvColumn* tree, UvColumnNode* parent, const UvPoint* value) {
  return NewColumnNode(g, tree->head, parent, tree->head, value, kUvRed);
}
UvMapNode* NewLeaf(Guest& g, UvMap* tree, UvMapNode* parent, const UvMapEntry* value) {
  UvMapNode* node = AllocateNode<UvMapNode>(g);
  if (node != nullptr) {
    ConstructMapNode(g, node, tree->head, parent, tree->head, value, kUvRed);
  }
  return node;
}

void DestroyValue(Guest&, UvColumnNode*) {}
void DestroyValue(Guest& g, UvMapNode* node) { game::UvColumnDestroy(g, &node->value.column); }

template <typename Tree>
void Construct(Guest& g, Tree* tree) {
  using Node = typename Tree::Node;
  Node* head = NewHead<Node>(g);
  tree->head = head;
  head->is_head = 1;
  head->parent = head;
  head->left = head;
  head->right = head;
  tree->size = 0;
}

// --- Insert ---

// The containers' messages (read-only data).
constexpr uint32_t kTreeTooLong = 0x82000D28;     // "map/set<T> too long"
constexpr uint32_t kBadTreeIterator = 0x82000D0C;  // "invalid map/set<T> iterator"

// Insert's and EraseNode's frames: their errors' records sit there.
template <typename Tree>
constexpr uint32_t kInsertFrame = std::is_same_v<Tree, UvColumn> ? 208u : 224u;
constexpr uint32_t kEraseNodeFrame = 224;

// Links a new red node under `parent` (on its left when `add_left`), then
// recolors and rotates up the tree. A tree at its largest size raises its
// length error first and inserts anyway.
template <typename Tree, typename Value>
typename Tree::Node* Insert(Guest& g, Tree* tree, bool add_left, typename Tree::Node* parent,
                            const Value* value) {
  using Node = typename Tree::Node;
  if (tree->size >= Tree::kMaxSize) {
    guest::StackFrame frame(g.ctx, kInsertFrame<Tree>);
    game::RaiseLogicError(g, frame, kTreeTooLong);
  }
  Node* node = NewLeaf(g, tree, parent, value);
  tree->size += 1;
  Node* head = tree->head;
  if (parent == head) {
    head->parent = node;
    head->left = node;
    head->right = node;
  } else if (add_left) {
    parent->left = node;
    if (parent == head->left) {
      head->left = node;
    }
  } else {
    parent->right = node;
    if (parent == head->right) {
      head->right = node;
    }
  }

  Node* x = node;
  while (x->parent->color == kUvRed) {
    Node* up = x->parent;
    Node* grandparent = up->parent;
    if (up == grandparent->left) {
      Node* uncle = grandparent->right;
      if (uncle->color == kUvRed) {
        up->color = kUvBlack;
        uncle->color = kUvBlack;
        grandparent->color = kUvRed;
        x = grandparent;
        continue;
      }
      if (x == up->right) {
        x = up;
        RotateLeft(tree, x);
      }
      x->parent->color = kUvBlack;
      x->parent->parent->color = kUvRed;
      RotateRight(tree, x->parent->parent.get());
    } else {
      Node* uncle = grandparent->left;
      if (uncle->color == kUvRed) {
        up->color = kUvBlack;
        uncle->color = kUvBlack;
        grandparent->color = kUvRed;
        x = grandparent;
        continue;
      }
      if (x == up->left) {
        x = up;
        RotateRight(tree, x);
      }
      x->parent->color = kUvBlack;
      x->parent->parent->color = kUvRed;
      RotateLeft(tree, x->parent->parent.get());
    }
  }
  tree->head->parent->color = kUvBlack;
  return node;
}

// Adds the value unless its key is there.
template <typename Tree, typename Value>
UvInsertion<typename Tree::Node> InsertUnique(Guest& g, Tree* tree, const Value* value) {
  using Node = typename Tree::Node;
  Node* head = tree->head;
  Node* parent = head;
  bool add_left = true;
  const double key = value->key;
  for (Node* node = head->parent; !node->is_head;) {
    parent = node;
    add_left = key < node->value.key;
    node = add_left ? node->left : node->right;
  }
  Node* before = parent;
  if (add_left) {
    if (parent == head->left) {
      return {Insert(g, tree, true, parent, value), true};
    }
    before = Previous(parent);
  }
  if (before->value.key < key) {
    return {Insert(g, tree, add_left, parent, value), true};
  }
  return {before, false};
}

// --- Erase ---

template <typename Tree>
void EraseSubtree(Guest& g, Tree* tree, typename Tree::Node* node) {
  while (!node->is_head) {
    EraseSubtree(g, tree, node->right.get());
    auto* left = node->left.get();
    DestroyValue(g, node);
    OperatorDelete(g, node);
    node = left;
  }
}

template <typename Tree>
void Clear(Guest& g, Tree* tree) {
  EraseSubtree(g, tree, tree->head->parent.get());
  auto* head = tree->head.get();
  head->parent = head;
  tree->size = 0;
  head->left = head;
  head->right = head;
}

// Unlinks a node, rebalances, frees it. Returns the next node. Erasing the
// head raises the bad iterator error, then goes on with the head as the node.
template <typename Tree>
typename Tree::Node* EraseNode(Guest& g, Tree* tree, typename Tree::Node* erased) {
  using Node = typename Tree::Node;
  if (erased->is_head) {
    guest::StackFrame frame(g.ctx, kEraseNodeFrame);
    game::RaiseLogicError(g, frame, kBadTreeIterator);
  }
  Node* const next = Next(erased);
  Node* head = tree->head;
  Node* fix;
  Node* fix_parent;
  Node* replacement = erased;
  if (erased->left->is_head) {
    fix = erased->right;
  } else if (erased->right->is_head) {
    fix = erased->left;
  } else {
    replacement = next;
    fix = replacement->right;
  }

  if (replacement == erased) {
    // At most one child: it takes the erased node's place.
    fix_parent = erased->parent;
    if (!fix->is_head) {
      fix->parent = fix_parent;
    }
    if (head->parent == erased) {
      head->parent = fix;
    } else if (fix_parent->left == erased) {
      fix_parent->left = fix;
    } else {
      fix_parent->right = fix;
    }
    if (head->left == erased) {
      head->left = fix->is_head ? fix_parent : Leftmost(fix);
    }
    if (head->right == erased) {
      head->right = fix->is_head ? fix_parent : Rightmost(fix);
    }
  } else {
    // Two children: the next node moves into the erased node's place.
    erased->left->parent = replacement;
    replacement->left = erased->left;
    if (replacement == erased->right) {
      fix_parent = replacement;
    } else {
      fix_parent = replacement->parent;
      if (!fix->is_head) {
        fix->parent = fix_parent;
      }
      fix_parent->left = fix;
      replacement->right = erased->right;
      erased->right->parent = replacement;
    }
    if (head->parent == erased) {
      head->parent = replacement;
    } else if (erased->parent->left == erased) {
      erased->parent->left = replacement;
    } else {
      erased->parent->right = replacement;
    }
    replacement->parent = erased->parent;
    const uint8_t color = replacement->color;
    replacement->color = erased->color;
    erased->color = color;
  }

  if (erased->color == kUvBlack) {
    // A black node went: recolor and rotate from the fix point up.
    while (fix != tree->head->parent && fix->color == kUvBlack) {
      if (fix == fix_parent->left) {
        Node* sibling = fix_parent->right;
        if (sibling->color == kUvRed) {
          sibling->color = kUvBlack;
          fix_parent->color = kUvRed;
          RotateLeft(tree, fix_parent);
          sibling = fix_parent->right;
        }
        if (!sibling->is_head) {
          if (sibling->left->color == kUvBlack && sibling->right->color == kUvBlack) {
            sibling->color = kUvRed;
          } else {
            if (sibling->right->color == kUvBlack) {
              sibling->left->color = kUvBlack;
              sibling->color = kUvRed;
              RotateRight(tree, sibling);
              sibling = fix_parent->right;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = kUvBlack;
            sibling->right->color = kUvBlack;
            RotateLeft(tree, fix_parent);
            break;
          }
        }
      } else {
        Node* sibling = fix_parent->left;
        if (sibling->color == kUvRed) {
          sibling->color = kUvBlack;
          fix_parent->color = kUvRed;
          RotateRight(tree, fix_parent);
          sibling = fix_parent->left;
        }
        if (!sibling->is_head) {
          if (sibling->right->color == kUvBlack && sibling->left->color == kUvBlack) {
            sibling->color = kUvRed;
          } else {
            if (sibling->left->color == kUvBlack) {
              sibling->right->color = kUvBlack;
              sibling->color = kUvRed;
              RotateLeft(tree, sibling);
              sibling = fix_parent->left;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = kUvBlack;
            sibling->left->color = kUvBlack;
            RotateRight(tree, fix_parent);
            break;
          }
        }
      }
      fix = fix_parent;
      fix_parent = fix->parent;
    }
    fix->color = kUvBlack;
  }

  DestroyValue(g, erased);
  OperatorDelete(g, erased);
  if (tree->size != 0) {
    tree->size -= 1;
  }
  return next;
}

// Erases [first, last): the whole tree at once when that's all of it.
template <typename Tree>
typename Tree::Node* Erase(Guest& g, Tree* tree, typename Tree::Node* first,
                           typename Tree::Node* last) {
  if (first == tree->head->left && last == tree->head) {
    Clear(g, tree);
    return tree->head->left;
  }
  while (first != last) {
    auto* erased = first;
    first = Next(first);
    EraseNode(g, tree, erased);
  }
  return first;
}

template <typename Tree>
void Destroy(Guest& g, Tree* tree) {
  Erase(g, tree, tree->head->left.get(), tree->head.get());
  OperatorDelete(g, tree->head);
  tree->head = nullptr;
  tree->size = 0;
}

// --- Copy ---

// Copies a subtree under `parent`; returns its root, or the head for an empty one.
UvColumnNode* CopySubtree(Guest& g, UvColumn* tree, const UvColumnNode* from,
                          UvColumnNode* parent) {
  UvColumnNode* root = tree->head;
  if (!from->is_head) {
    UvColumnNode* node =
        NewColumnNode(g, tree->head, parent, tree->head, &from->value, from->color);
    if (root->is_head) {
      root = node;
    }
    node->left = CopySubtree(g, tree, from->left, node);
    node->right = CopySubtree(g, tree, from->right, node);
  }
  return root;
}

}  // namespace

// --- UvColumn ---

void game::UvColumnConstruct(Guest& g, UvColumn* column) { Construct(g, column); }

void game::UvColumnDestroy(Guest& g, UvColumn* column) { Destroy(g, column); }

void game::UvColumnCopy(Guest& g, UvColumn* to, const UvColumn* from) {
  UvColumnNode* head = to->head;
  head->parent = CopySubtree(g, to, from->head->parent, head);
  to->size = from->size;
  head = to->head;
  if (head->parent->is_head) {
    head->left = head;
    head->right = head;
  } else {
    head->left = Leftmost(head->parent.get());
    head->right = Rightmost(head->parent.get());
  }
}

UvColumnNode* game::UvColumnFind(UvColumn* column, double key) { return Find(column, key); }

UvInsertion<UvColumnNode> game::UvColumnInsertUnique(Guest& g, UvColumn* column,
                                                     const UvPoint* value) {
  return InsertUnique(g, column, value);
}

// --- UvMap ---

void game::UvMapConstruct(Guest& g, UvMap* map) { Construct(g, map); }

void game::UvMapDestroy(Guest& g, UvMap* map) { Destroy(g, map); }

UvMapNode* game::UvMapFind(UvMap* map, double key) { return Find(map, key); }

UvInsertion<UvMapNode> game::UvMapInsertUnique(Guest& g, UvMap* map, const UvMapEntry* value) {
  return InsertUnique(g, map, value);
}

// --- Adapters ---

namespace {

using Key = guest::be<double>;

template <typename Tree>
void SetIterator(UvIterator<Tree>* iterator, Tree* tree, typename Tree::Node* node) {
  iterator->tree = tree;
  iterator->node = node;
}

// An iterator passed in a register: its tree in the high word, its node in the low.
template <typename Tree>
typename Tree::Node* NodeOf(uint64_t iterator) {
  return At<typename Tree::Node>(uint32_t(iterator));
}
template <typename Tree>
Tree* TreeOf(uint64_t iterator) {
  return At<Tree>(uint32_t(iterator >> 32));
}

// The adapters' answers, written as the game keeps them. Each returns the
// result's address.

template <typename Tree>
uint32_t AnswerIterator(UvIterator<Tree>* result, Tree* tree, typename Tree::Node* node) {
  SetIterator(result, tree, node);
  return guest::AddressOf(result);
}

template <typename Tree>
void Step(UvIterator<Tree>* iterator, bool forward) {
  auto* node = iterator->node.get();
  iterator->node = forward ? Next(node) : Previous(node);
}

template <typename Tree, typename Value>
uint32_t AnswerInsertUnique(Guest& g, UvInsertResult<Tree>* result, Tree* tree,
                            const Value* value) {
  const auto inserted = InsertUnique(g, tree, value);
  SetIterator(&result->where, tree, inserted.node);
  result->inserted = inserted.inserted ? 1 : 0;
  return guest::AddressOf(result);
}

// Erase (a range): the last node, with the first iterator's tree, or the
// tree's own when the whole tree went.
template <typename Tree>
uint32_t AnswerErase(Guest& g, UvIterator<Tree>* result, Tree* tree, uint64_t first,
                     uint64_t last) {
  auto* first_node = NodeOf<Tree>(first);
  auto* last_node = NodeOf<Tree>(last);
  const bool whole = first_node == tree->head->left && last_node == tree->head;
  auto* next = Erase(g, tree, first_node, last_node);
  return AnswerIterator(result, whole ? tree : TreeOf<Tree>(first), next);
}

}  // namespace

#define SBX_UV_MAPS_FALLBACK(address) \
  REX_FUNC_PROLOGUE();                \
  if (!On()) {                        \
    __imp__##address(ctx, base);      \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// UvColumn::LowerBoundNode and UvMap::LowerBoundNode: r3 the tree, r4 the
// key's address. Returns the node.
extern "C" REX_FUNC(sub_8212E528) {
  SBX_UV_MAPS_FALLBACK(sub_8212E528)
  ctx.r3.u64 = guest::AddressOf(LowerBound(At<UvColumn>(ctx.r3.u32), *At<Key>(ctx.r4.u32)));
}
extern "C" REX_FUNC(sub_8212E658) {
  SBX_UV_MAPS_FALLBACK(sub_8212E658)
  ctx.r3.u64 = guest::AddressOf(LowerBound(At<UvMap>(ctx.r3.u32), *At<Key>(ctx.r4.u32)));
}

// RotateLeft and RotateRight: r3 the tree, r4 the node.
extern "C" REX_FUNC(sub_8212E580) {
  SBX_UV_MAPS_FALLBACK(sub_8212E580)
  RotateLeft(At<UvColumn>(ctx.r3.u32), At<UvColumnNode>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_8212E5E8) {
  SBX_UV_MAPS_FALLBACK(sub_8212E5E8)
  RotateRight(At<UvColumn>(ctx.r3.u32), At<UvColumnNode>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_8212E6B0) {
  SBX_UV_MAPS_FALLBACK(sub_8212E6B0)
  RotateLeft(At<UvMap>(ctx.r3.u32), At<UvMapNode>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_8212E718) {
  SBX_UV_MAPS_FALLBACK(sub_8212E718)
  RotateRight(At<UvMap>(ctx.r3.u32), At<UvMapNode>(ctx.r4.u32));
}

// UvColumn::Decrement, UvMap::Decrement, UvMap::Increment, UvColumn::Increment:
// r3 the iterator.
extern "C" REX_FUNC(sub_8212DC20) {
  SBX_UV_MAPS_FALLBACK(sub_8212DC20)
  Step(At<UvIterator<UvColumn>>(ctx.r3.u32), false);
}
extern "C" REX_FUNC(sub_8212E788) {
  SBX_UV_MAPS_FALLBACK(sub_8212E788)
  Step(At<UvIterator<UvMap>>(ctx.r3.u32), false);
}
extern "C" REX_FUNC(sub_8212DCD0) {
  SBX_UV_MAPS_FALLBACK(sub_8212DCD0)
  Step(At<UvIterator<UvMap>>(ctx.r3.u32), true);
}
extern "C" REX_FUNC(sub_8212DD58) {
  SBX_UV_MAPS_FALLBACK(sub_8212DD58)
  Step(At<UvIterator<UvColumn>>(ctx.r3.u32), true);
}

// UvColumn::AllocateNodes and UvMap::AllocateNodes: r3 the count. Returns the
// block.
extern "C" REX_FUNC(sub_8212E838) {
  SBX_UV_MAPS_FALLBACK(sub_8212E838)
  ctx.r3.u64 = game::AllocateArray(g, ctx.r3.u32, uint32_t(sizeof(UvColumnNode)));
}
extern "C" REX_FUNC(sub_8212E8B0) {
  SBX_UV_MAPS_FALLBACK(sub_8212E8B0)
  ctx.r3.u64 = game::AllocateArray(g, ctx.r3.u32, uint32_t(sizeof(UvMapNode)));
}

// UvColumn::EraseSubtree and UvMap::EraseSubtree: r3 the tree, r4 the node.
extern "C" REX_FUNC(sub_8212E9B0) {
  SBX_UV_MAPS_FALLBACK(sub_8212E9B0)
  EraseSubtree(g, At<UvColumn>(ctx.r3.u32), At<UvColumnNode>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_82131310) {
  SBX_UV_MAPS_FALLBACK(sub_82131310)
  EraseSubtree(g, At<UvMap>(ctx.r3.u32), At<UvMapNode>(ctx.r4.u32));
}

// UvColumn::NewNode: r3 the tree, r4 left, r5 parent, r6 right, r7 the value's
// address, r8 the color. Returns the node.
extern "C" REX_FUNC(sub_8212EA10) {
  SBX_UV_MAPS_FALLBACK(sub_8212EA10)
  ctx.r3.u64 = guest::AddressOf(NewColumnNode(
      g, At<UvColumnNode>(ctx.r4.u32), At<UvColumnNode>(ctx.r5.u32), At<UvColumnNode>(ctx.r6.u32),
      At<UvPoint>(ctx.r7.u32), uint8_t(ctx.r8.u32)));
}

// UvMap::ConstructNode: r3 the node, r4 left, r5 parent, r6 right, r7 the
// value's address, r8 the color. Returns the node.
extern "C" REX_FUNC(sub_82130B40) {
  SBX_UV_MAPS_FALLBACK(sub_82130B40)
  UvMapNode* node = At<UvMapNode>(ctx.r3.u32);
  ConstructMapNode(g, node, At<UvMapNode>(ctx.r4.u32), At<UvMapNode>(ctx.r5.u32),
                   At<UvMapNode>(ctx.r6.u32), At<UvMapEntry>(ctx.r7.u32), uint8_t(ctx.r8.u32));
  ctx.r3.u64 = guest::AddressOf(node);
}

// UvColumn::Clear and UvMap::Clear: r3 the tree.
extern "C" REX_FUNC(sub_8212EA88) {
  SBX_UV_MAPS_FALLBACK(sub_8212EA88)
  Clear(g, At<UvColumn>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82131550) {
  SBX_UV_MAPS_FALLBACK(sub_82131550)
  Clear(g, At<UvMap>(ctx.r3.u32));
}

// UvColumn::CopySubtree: r3 the tree, r4 the node copied, r5 the copy's
// parent. Returns the copy's root.
extern "C" REX_FUNC(sub_8212EAE0) {
  SBX_UV_MAPS_FALLBACK(sub_8212EAE0)
  ctx.r3.u64 = guest::AddressOf(CopySubtree(g, At<UvColumn>(ctx.r3.u32),
                                            At<UvColumnNode>(ctx.r4.u32),
                                            At<UvColumnNode>(ctx.r5.u32)));
}

// UvColumn::NewHead and UvMap::NewHead. Return the node.
extern "C" REX_FUNC(sub_8212EB68) {
  SBX_UV_MAPS_FALLBACK(sub_8212EB68)
  ctx.r3.u64 = guest::AddressOf(NewHead<UvColumnNode>(g));
}
extern "C" REX_FUNC(sub_8212EBC8) {
  SBX_UV_MAPS_FALLBACK(sub_8212EBC8)
  ctx.r3.u64 = guest::AddressOf(NewHead<UvMapNode>(g));
}

// LowerBound and Find of each tree: r3 the result iterator, r4 the tree, r5
// the key's address. Return the result.
extern "C" REX_FUNC(sub_8212EC28) {
  SBX_UV_MAPS_FALLBACK(sub_8212EC28)
  UvIterator<UvColumn>* result = At<UvIterator<UvColumn>>(ctx.r3.u32);
  UvColumn* tree = At<UvColumn>(ctx.r4.u32);
  const double key = *At<Key>(ctx.r5.u32);
  ctx.r3.u64 = AnswerIterator(result, tree, LowerBound(tree, key));
}
extern "C" REX_FUNC(sub_8212EC88) {
  SBX_UV_MAPS_FALLBACK(sub_8212EC88)
  UvIterator<UvMap>* result = At<UvIterator<UvMap>>(ctx.r3.u32);
  UvMap* tree = At<UvMap>(ctx.r4.u32);
  const double key = *At<Key>(ctx.r5.u32);
  ctx.r3.u64 = AnswerIterator(result, tree, LowerBound(tree, key));
}
extern "C" REX_FUNC(sub_8212EE50) {
  SBX_UV_MAPS_FALLBACK(sub_8212EE50)
  UvIterator<UvColumn>* result = At<UvIterator<UvColumn>>(ctx.r3.u32);
  UvColumn* tree = At<UvColumn>(ctx.r4.u32);
  const double key = *At<Key>(ctx.r5.u32);
  ctx.r3.u64 = AnswerIterator(result, tree, Find(tree, key));
}
extern "C" REX_FUNC(sub_8212EEF0) {
  SBX_UV_MAPS_FALLBACK(sub_8212EEF0)
  UvIterator<UvMap>* result = At<UvIterator<UvMap>>(ctx.r3.u32);
  UvMap* tree = At<UvMap>(ctx.r4.u32);
  const double key = *At<Key>(ctx.r5.u32);
  ctx.r3.u64 = AnswerIterator(result, tree, Find(tree, key));
}

// UvColumn::Copy: r3 the column (empty), r4 the one copied.
extern "C" REX_FUNC(sub_8212ECE8) {
  SBX_UV_MAPS_FALLBACK(sub_8212ECE8)
  game::UvColumnCopy(g, At<UvColumn>(ctx.r3.u32), At<UvColumn>(ctx.r4.u32));
}

// The constructors and destructors: r3 the tree.
extern "C" REX_FUNC(sub_8212EDA0) {
  SBX_UV_MAPS_FALLBACK(sub_8212EDA0)
  game::UvColumnConstruct(g, At<UvColumn>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_8212EDF8) {
  SBX_UV_MAPS_FALLBACK(sub_8212EDF8)
  game::UvMapConstruct(g, At<UvMap>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82130AD0) {
  SBX_UV_MAPS_FALLBACK(sub_82130AD0)
  game::UvColumnDestroy(g, At<UvColumn>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82131B28) {
  SBX_UV_MAPS_FALLBACK(sub_82131B28)
  game::UvMapDestroy(g, At<UvMap>(ctx.r3.u32));
}

// UvColumn::Insert and UvMap::Insert: r3 the result iterator, r4 the tree,
// r5 add on the left (a byte), r6 the parent, r7 the value's address. Return
// the result.
extern "C" REX_FUNC(sub_82130270) {
  SBX_UV_MAPS_FALLBACK(sub_82130270)
  auto* result = At<UvIterator<UvColumn>>(ctx.r3.u32);
  UvColumn* tree = At<UvColumn>(ctx.r4.u32);
  auto* node = Insert(g, tree, uint8_t(ctx.r5.u32) != 0, At<UvColumnNode>(ctx.r6.u32),
                      At<UvPoint>(ctx.r7.u32));
  ctx.r3.u64 = AnswerIterator(result, tree, node);
}
extern "C" REX_FUNC(sub_82130BA0) {
  SBX_UV_MAPS_FALLBACK(sub_82130BA0)
  auto* result = At<UvIterator<UvMap>>(ctx.r3.u32);
  UvMap* tree = At<UvMap>(ctx.r4.u32);
  auto* node = Insert(g, tree, uint8_t(ctx.r5.u32) != 0, At<UvMapNode>(ctx.r6.u32),
                      At<UvMapEntry>(ctx.r7.u32));
  ctx.r3.u64 = AnswerIterator(result, tree, node);
}

// UvColumn::InsertUnique and UvMap::InsertUnique: r3 the result, r4 the tree,
// r5 the value's address. Return the result.
extern "C" REX_FUNC(sub_821308A8) {
  SBX_UV_MAPS_FALLBACK(sub_821308A8)
  ctx.r3.u64 = AnswerInsertUnique(g, At<UvInsertResult<UvColumn>>(ctx.r3.u32),
                                  At<UvColumn>(ctx.r4.u32), At<UvPoint>(ctx.r5.u32));
}
extern "C" REX_FUNC(sub_82130DE8) {
  SBX_UV_MAPS_FALLBACK(sub_82130DE8)
  ctx.r3.u64 = AnswerInsertUnique(g, At<UvInsertResult<UvMap>>(ctx.r3.u32),
                                  At<UvMap>(ctx.r4.u32), At<UvMapEntry>(ctx.r5.u32));
}

// UvColumn::EraseNode and UvMap::EraseNode: r3 the result iterator, r4 the
// tree, r5 the iterator (its tree in the high word). Return the result: the
// next node, with the iterator's tree.
extern "C" REX_FUNC(sub_821304A8) {
  SBX_UV_MAPS_FALLBACK(sub_821304A8)
  auto* result = At<UvIterator<UvColumn>>(ctx.r3.u32);
  const uint64_t where = ctx.r5.u64;
  auto* next = EraseNode(g, At<UvColumn>(ctx.r4.u32), NodeOf<UvColumn>(where));
  ctx.r3.u64 = AnswerIterator(result, TreeOf<UvColumn>(where), next);
}
extern "C" REX_FUNC(sub_82130F08) {
  SBX_UV_MAPS_FALLBACK(sub_82130F08)
  auto* result = At<UvIterator<UvMap>>(ctx.r3.u32);
  const uint64_t where = ctx.r5.u64;
  auto* next = EraseNode(g, At<UvMap>(ctx.r4.u32), NodeOf<UvMap>(where));
  ctx.r3.u64 = AnswerIterator(result, TreeOf<UvMap>(where), next);
}

// UvColumn::Erase and UvMap::Erase: r3 the result iterator, r4 the tree, r5
// and r6 the first and last iterators. Return the result.
extern "C" REX_FUNC(sub_821309C8) {
  SBX_UV_MAPS_FALLBACK(sub_821309C8)
  ctx.r3.u64 = AnswerErase(g, At<UvIterator<UvColumn>>(ctx.r3.u32), At<UvColumn>(ctx.r4.u32),
                           ctx.r5.u64, ctx.r6.u64);
}
extern "C" REX_FUNC(sub_821317C8) {
  SBX_UV_MAPS_FALLBACK(sub_821317C8)
  ctx.r3.u64 = AnswerErase(g, At<UvIterator<UvMap>>(ctx.r3.u32), At<UvMap>(ctx.r4.u32),
                           ctx.r5.u64, ctx.r6.u64);
}
