// The app framework: main, the run loop (App::Run), the
// framework's set-up and service factories, the frame start, its getters and
// interface thunks, and the C++ library containers the run loop and the app
// use (game/app.h).
//
// The containers' error paths (an allocation count too big, a container too
// long) are left to the recompiled functions, run from the start. The checked
// iterators' traps only log in the recompiled code, so ours have none.

#include "base/settings.h"
#include "game/app.h"
#include "game/app_states.h"
#include "game/c_runtime.h"
#include "game/command_list.h"
#include "game/critical_section.h"
#include "game/input.h"
#include "game/library_leftovers.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/model.h"
#include "game/platform_objects.h"
#include "game/race_camera.h"
#include "game/render_queue.h"
#include "game/render_services.h"
#include "game/scene_points.h"
#include "game/system_library.h"
#include "game/threads.h"
#include "game/video_output.h"
#include "game/save_interface.h"
#include "game/file_layer.h"
#include "game/post_effect_objects.h"
#include "game/sound_cues.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/device_link.h"
#include "renderer/replay_hooks.h"
#include "subtick/renderer_hooks.h"

#ifdef SBX_RENDERER
#include "renderer/renderer.h"
#include "subtick/frame_pacer.h"
#endif

#include <bit>
#include <cstring>


#define SBX_FRAMEWORK_FALLBACK(name)       \
  GUEST_FUNC_PROLOGUE();                   \
  guest::Guest g(ctx, base);

// Getters: the object's byte or word at `offset`.
#define SBX_FRAMEWORK_BYTE(name, offset)                         \
  extern "C" GUEST_FUNC(name) {                                  \
    SBX_FRAMEWORK_FALLBACK(name)                                 \
    ctx.r3.u64 = *guest::At<uint8_t>(ctx.r3.u32 + (offset));     \
  }
#define SBX_FRAMEWORK_WORD(name, offset)                             \
  extern "C" GUEST_FUNC(name) {                                      \
    SBX_FRAMEWORK_FALLBACK(name)                                     \
    ctx.r3.u64 = *guest::At<guest::u32_be>(ctx.r3.u32 + (offset));   \
  }
// r3 is an interface `adjust` bytes into the framework; returns the
// framework's word at `offset`.
#define SBX_FRAMEWORK_THUNK(name, adjust, offset)                                 \
  extern "C" GUEST_FUNC(name) {                                                   \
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
SBX_FRAMEWORK_WORD(sub_820A5A68, 48)  // Identical code: the framework's +48 (its thunks 82090918, 82090960, 82090990).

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

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return game::memory::OperatorNew(g, bytes); }
void OperatorDelete(Guest& g, uint32_t block) { game::memory::OperatorDelete(g, block); }

// --- Jobs: the job interface, the pool job, deleting and clearing ---

using game::app::PoolJob;

// The job interface (vtable 0x82000EB0: slot 0 its deleting destructor, the
// rest pure) and the second interface's base, as the destructors leave them.
constexpr uint32_t kJobBaseVtable = 0x82000EB0;
constexpr uint32_t kJobSecondBaseVtable = 0x82000AB8;

// PoolJob's virtuals (vtable 0x82002820; its second interface at +4,
// 0x82002818).
// 2 Started, 3 Finished, 5 Run, 6 IsSkipped.
struct PoolJobSlots {
  static constexpr uint32_t kPosted = 1;
  static constexpr uint32_t kSkip = 4;
  static constexpr uint32_t kCall = 7;  // Runs the payload.
};

// A pool job with a Delegate payload (+24), as the services and tasks hold
// theirs.
struct DelegateJob {
  PoolJob job;
  Delegate call;
};
GUEST_SIZE(DelegateJob, 36);
GUEST_OFFSET(DelegateJob, call, 24);

// Deletes the object in *slot through its virtual `delete_slot` (flag 1:
// freed) and clears the slot (sub_82090410 with virtual 0, sub_82090460 with 4).
void DeleteAndClear(Guest& g, u32_be* slot, uint32_t delete_slot) {
  guest::StackFrame frame(g.ctx, 96);
  if (*slot == 0) {
    return;
  }
  g.CallVirtual(At<void>(*slot), delete_slot, 1u);
  *slot = 0;
}

void DeleteAndClear(Guest& g, u32_be* slot) {
  DeleteAndClear(g, slot, guest::kDeletingDestructorSlot);
}

// The graphics service's deleting destructor is its virtual 4 (sub_82098D18).
constexpr uint32_t kGraphicsDeleteSlot = 4;

// PoolJob::Posted (slot 1): the owner interface it was posted to (a pool's
// +4) and whether Wait has to wait for it.
void JobPosted(PoolJob* job, uint32_t owner, uint8_t wait) {
  job->result = owner;
  job->unknown_17 = wait;
  job->state = 1;
  job->unknown_18 = 1;
}

// PoolJob::Started (slot 2): the worker running it.
void JobStarted(PoolJob* job, uint32_t worker) {
  job->unknown_8 = worker;
  job->state = 2;
}

// PoolJob::Run (slot 5): its slot 7 with its second interface.
void RunJob(Guest& g, PoolJob* job) {
  const uint32_t second = job != nullptr ? AddressOf(&job->second_vtable) : 0;
  g.CallVirtual(job, PoolJobSlots::kCall, second);
}

// Job::Wait (sub_82095138): a posted job waits for its owner to hand it back
// (the owner's slot 1).
void JobWait(Guest& g, PoolJob* job) {
  constexpr uint32_t kWaitForJobSlot = 1;
  guest::StackFrame frame(g.ctx, 96);
  if (job->unknown_18 == 0) {
    return;
  }
  g.CallVirtual(At<void>(job->result), kWaitForJobSlot, job);
  job->unknown_18 = 0;
}

// The pool job's destructor: its interfaces back to the bases'.
void DestroyJob(PoolJob* job) {
  job->second_vtable = kJobSecondBaseVtable;
  job->vtable = kJobBaseVtable;
}

void DestroyDelegateJob(DelegateJob* job) {
  job->call.vtable = Delegate::kBaseVtable;
  DestroyJob(&job->job);
}

using game::memory::DeleteIfFlagged;

// --- std::list<void*> ranges (the pool's job lists) ---

using game::PtrList;
using game::PtrListIterator;
using game::PtrListNode;

// PtrList::Erase (sub_82118970): `result` gets the iterator after the node.
PtrListIterator EraseListNode(Guest& g, uint32_t result, PtrList* list, PtrListNode* node) {
  PtrListIterator where;
  where.list = list;
  where.node = node;
  return *game::PtrListErase(g, At<PtrListIterator>(result), list, where);
}

// PtrList::Erase(first, last) (sub_82095910): the list cleared at once when
// the range is all of it; returns `last` (the head after a clear).
PtrListIterator EraseListRange(Guest& g, PtrList* list, PtrListIterator first,
                               PtrListIterator last) {
  constexpr uint32_t kEraseResult = 80;
  guest::StackFrame frame(g.ctx, 144);
  if (first.node.get() == list->head->next.get() && last.node.get() == list->head.get()) {
    game::ListClear(g, list);  // PtrList::Clear
    PtrListIterator end;
    end.list = list;
    end.node = list->head;
    return end;
  }
  while (first.node.get() != last.node.get()) {
    first = EraseListNode(g, frame.Local(kEraseResult), list, first.node);
  }
  return last;
}

uint32_t ReadWordAgain(const u32_be* word) {
  return std::byteswap(*reinterpret_cast<const volatile uint32_t*>(&word->raw));
}

// --- The debug font ---

// The debug font's state (one, at kDebugFontPosition): the pen, the color
// and the font texture, and the chunk and vertices of the text being drawn.
// Glyphs are 8 x 16 cells of a 256 x 256 texture, 16 to a row.
struct DebugFont {
  guest::i32_be x, y;
  guest::i32_be line_x, line_y;  // Where a new line starts.
  uint8_t color[4];       // Red, green, blue, alpha.
  u32_be xpr;             // The font's XPR ("DebFont" in it).
  u32_be chunk;           // The text's chunk header slot, while one is drawn.
  u32_be vertices;        // The next glyph's six vertices, while one is drawn.
  guest::f32_be texture_width;
  guest::f32_be texture_height;
  u32_be sort_key;  // Handed to the render queue with the chunk.
  uint8_t lock[28];  // A critical section around Print.
};
GUEST_OFFSET(DebugFont, color, 16);
GUEST_OFFSET(DebugFont, xpr, 20);
GUEST_OFFSET(DebugFont, vertices, 28);
GUEST_OFFSET(DebugFont, sort_key, 40);
GUEST_OFFSET(DebugFont, lock, 44);
constexpr uint32_t kDebugFontPosition = 0x8296E140;
constexpr uint32_t kDebugFontEnabled = 0x8264EAA0;  // [byte] set by Init.

DebugFont* TheDebugFont() { return At<DebugFont>(kDebugFontPosition); }

void SetDebugFontPosition(uint32_t x, uint32_t y) {
  DebugFont* font = TheDebugFont();
  font->line_x = int32_t(x);
  font->line_y = int32_t(y);
  font->x = int32_t(x);
  font->y = int32_t(y);
}

constexpr float kGlyphWidth = 8.0f;    // 0x82000C44
constexpr float kGlyphHeight = 16.0f;  // 0x820021AC
constexpr int32_t kGlyphAdvance = 8;
constexpr int32_t kLineAdvance = 16;
constexpr uint32_t kGlyphVertices = 6;
constexpr uint32_t kFontTextureName = 0x82068DD0;  // "DebFont"

// DebugFont::Init: the font's XPR made from the loaded file; white, at (32, 0).
uint32_t DebugFontInit(Guest& g, uint32_t xpr_file) {
  constexpr float kTextureSize = 256.0f;  // 0x82001F84
  DebugFont* font = TheDebugFont();
  *At<uint8_t>(kDebugFontEnabled) = 1;
  font->x = 0;
  font->y = 0;
  font->line_x = 0;
  font->line_y = 0;
  std::memset(font->color, 0, sizeof(font->color));
  font->line_x = 32;
  font->line_y = 0;
  font->x = 32;
  font->y = 0;
  font->color[0] = 255;
  font->color[1] = 255;
  font->color[2] = 255;
  font->color[3] = 255;
  game::XPR* xpr =
      At<game::XPR>(game::memory::OperatorNew(g, uint32_t(sizeof(game::XPR))));  // operator new
  if (xpr != nullptr) {
    game::XprConstruct(xpr);
  }
  font->xpr = AddressOf(xpr);
  const uint32_t created = texture_library::CreateXpr(g, xpr, xpr_file);  // XPR::Create (wrapped)
  font->texture_width = kTextureSize;
  font->texture_height = kTextureSize;
  return created;
}

// DebugFont::DeleteTexture: the font's XPR freed.
void DebugFontDeleteTexture(Guest& g) {
  DebugFont* font = TheDebugFont();
  if (game::XPR* xpr = At<game::XPR>(font->xpr)) {
    game::XprFree(g, xpr);
    game::memory::OperatorDelete(g, xpr);  // operator delete
    font->xpr = 0;
  }
}

// A slot's words, written as the original writes them: a full list hands
// out address 0, and the words still go there.
guest::u32_be* SlotWords(uint32_t slot) { return reinterpret_cast<guest::u32_be*>(guest::Host(slot)); }

uint32_t TakeSlot(Guest& g, game::CommandList* list) { return game::CommandListTake(g, list, 1); }

// Counts the glyphs the text draws: spaces, new lines and ~ codes ("~cRGB"
// sets the color, ~ and another letter is skipped) draw none.
uint32_t CountGlyphs(const char* text) {
  uint32_t count = 0;
  for (const char* c = text; *c != 0; c++) {
    if (*c == ' ' || *c == '\n') {
      continue;
    }
    if (*c != '~') {
      count++;
      continue;
    }
    c++;
    if (*c == 0) {
      break;
    }
    if (*c == 'c' || *c == 'C') {
      if (c[1] == 0 || c[2] == 0 || c[3] == 0) {
        break;
      }
      c += 3;
    }
  }
  return count;
}

// DebugFont::BeginText: the text's chunk opened, its state set (the font
// texture, the blend and draw states) and its vertices taken; false with no glyphs.
bool DebugFontBeginText(Guest& g, game::CommandList* list, const char* text) {
  DebugFont* font = TheDebugFont();
  font->vertices = 0;
  const uint32_t vertex_count = CountGlyphs(text) * kGlyphVertices;
  if (vertex_count == 0) {
    return false;
  }
  game::CommandListOpenChunk(g, list);
  uint32_t slot = TakeSlot(g, list);
  font->chunk = slot;
  reinterpret_cast<game::CommandChunkHeader*>(guest::Host(slot))->kind = 5;
  SlotWords(slot)[1] = 0;

  // Each state command's words, in the order the original writes them.
  struct Write {
    int word;
    uint32_t value;
  };
  auto put = [&](std::initializer_list<Write> writes) {
    const uint32_t taken = TakeSlot(g, list);
    for (const Write& write : writes) {
      SlotWords(taken)[write.word] = write.value;
    }
  };
  put({{2, 0}, {0, 4}, {1, 1}});
  slot = TakeSlot(g, list);
  SlotWords(slot)[0] = 0;
  SlotWords(slot)[1] = game::XprFindTexture(g, At<game::XPR>(uint32_t(font->xpr)), kFontTextureName);  // XPR::FindTexture
  put({{0, 1}, {1, 4}, {2, 0}});
  put({{1, 1}, {0, 60}});
  put({{0, 72}, {1, 6}});
  put({{0, 76}, {1, 7}});
  put({{1, 0}, {0, 56}});
  put({{2, 0}, {1, 3}, {0, 2}});
  put({{0, 0}, {1, 20}, {2, 0}});
  put({{0, 0}, {1, 16}, {2, 0}});
  put({{0, 0}, {1, 24}, {2, 2}});
  put({{1, 1}, {0, 13}, {2, 0}});
  put({{0, 4}, {1, 1}, {2, 2}});
  put({{0, 5}, {1, vertex_count}, {2, 0}});
  font->vertices = game::CommandListTakeVertices(g, list, vertex_count, false);
  return true;
}

// DebugFont::AddGlyph: the glyph's quad (two triangles) at the pen.
void DebugFontAddGlyph(double x, double y, uint32_t character) {
  constexpr float kOne = 1.0f;  // 0x82000A20
  DebugFont* font = TheDebugFont();
  const uint32_t column = character & 15;
  const uint32_t row = (character >> 4) & 15;
  const float inverse_width = kOne / font->texture_width;
  const float inverse_height = kOne / font->texture_height;
  const float right = float(x + double(kGlyphWidth));
  const float bottom = float(y + double(kGlyphHeight));
  const uint32_t color = uint32_t(font->color[3]) << 24 | uint32_t(font->color[0]) << 16 |
                         uint32_t(font->color[1]) << 8 | font->color[2];
  const float u0 = float(column) * kGlyphWidth * inverse_width;
  const float v0 = float(row) * kGlyphHeight * inverse_height;
  const float cell_u = inverse_width * kGlyphWidth;
  const float cell_v = inverse_height * kGlyphHeight;
  const float u1 = cell_u + u0;  // Not fused: separate rounding as the original.
  const float v1 = cell_v + v0;
  const float left = float(x);
  const float top = float(y);
  game::PrimitiveVertex* vertex = reinterpret_cast<game::PrimitiveVertex*>(guest::Host(font->vertices));
  const float corners[6][4] = {{left, top, u0, v0},     {right, top, u1, v0},
                               {left, bottom, u0, v1},  {left, bottom, u0, v1},
                               {right, top, u1, v0},    {right, bottom, u1, v1}};
  for (const auto& corner : corners) {
    vertex->x = corner[0];
    vertex->y = corner[1];
    vertex->z = kOne;
    vertex->color = color;
    vertex->u = corner[2];
    vertex->v = corner[3];
    vertex++;
  }
  font->vertices = font->vertices + kGlyphVertices * sizeof(game::PrimitiveVertex);
}

// DebugFont::EndText: the draw and the chunk's end, and the chunk handed to the queue.
void DebugFontEndText(Guest& g, game::CommandList* list, void* queue) {
  DebugFont* font = TheDebugFont();
  if (font->vertices == 0) {
    return;
  }
  uint32_t slot = TakeSlot(g, list);
  SlotWords(slot)[0] = 15;
  SlotWords(slot)[1] = 1;
  SlotWords(slot)[2] = 0;
  TakeSlot(g, list);  // Taken and left as it was.
  slot = TakeSlot(g, list);
  SlotWords(slot)[1] = 0;
  SlotWords(slot)[0] = 36;
  SlotWords(slot)[2] = 0;
  game::CommandListCloseChunk(list);
  if (font->chunk != 0) {
    constexpr float kZero = 0.0f;  // 0x82000A24
    g.ctx.f1.f64 = double(kZero);
    g.CallVirtual(queue, game::RenderQueueSlots::kSubmit, uint32_t(font->chunk),
                  uint32_t(font->sort_key));
  }
  font->vertices = 0;
  font->chunk = 0;
}

// The digit of a ~c code as a color byte (0 to 9 times 32, at most 255).
uint8_t ColorDigit(char digit) {
  const int32_t value = (int32_t(digit) - '0') * 32;
  return uint8_t(value > 255 ? 255 : value);
}

// DebugFont::Print's text, formatted: a glyph each, the pen moved on; the
// lock held. `text` is on the guest stack.
void DebugFontDraw(Guest& g, game::CommandList* list, void* queue, uint32_t text) {
  DebugFont* font = TheDebugFont();
  const bool begun = DebugFontBeginText(g, list, At<char>(text));
  int32_t x = font->x;
  int32_t y = font->y;
  for (const char* c = At<char>(text); *c != 0; c++) {
    if (*c == ' ') {
      x += kGlyphAdvance;
      font->x = x;
    } else if (*c == '\n') {
      x = font->line_x;
      y += kLineAdvance;
      font->x = x;
      font->y = y;
    } else if (*c == '~') {
      c++;
      if (*c == 0) {
        break;
      }
      if (*c != 'c' && *c != 'C') {
        continue;
      }
      if (c[1] == 0 || c[2] == 0 || c[3] == 0) {
        break;
      }
      font->color[0] = ColorDigit(c[1]);
      font->color[1] = ColorDigit(c[2]);
      font->color[2] = ColorDigit(c[3]);
      c += 3;
    } else {
      DebugFontAddGlyph(double(float(double(x))), double(float(double(y))), uint8_t(*c));
      x = font->x + kGlyphAdvance;
      font->x = x;
      y = font->y;
    }
  }
  if (begun) {
    DebugFontEndText(g, list, queue);
  }
}

// --- std::map<unsigned, Delegate*> ---


// HandlerMap::AllocateNodes
HandlerNode* AllocateNodes(Guest& g, uint32_t count) {
  return At<HandlerNode>(game::AllocateArray(g, count, uint32_t(sizeof(HandlerNode))));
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

// HandlerMap::LowerBoundNode (sub_82091CF8): the first node whose key isn't
// below `key` (keys compared unsigned), the head for none.
HandlerNode* LowerBoundNode(HandlerMap* map, uint32_t key) {
  HandlerNode* found = map->head;
  HandlerNode* node = found->parent;
  while (!node->is_head) {
    if (node->key < key) {
      node = node->right;
    } else {
      found = node;
      node = node->left;
    }
  }
  return found;
}

// HandlerMap::Find (sub_820920B0): the key's node, or the end.
HandlerMapIterator FindInMap(Guest& g, HandlerMap* map, uint32_t key) {
  guest::StackFrame frame(g.ctx, 128);
  HandlerMapIterator it;
  it.map = map;
  it.node = LowerBoundNode(map, key);
  if (it.node.get() == map->head.get() || key < it.node->key) {
    it.node = map->head;
  }
  return it;
}

// HandlerMap::EraseSubtree (sub_8209A2D0): `node` and everything under it
// freed, right subtrees first by recursion, down the left side by loop.
void EraseSubtree(Guest& g, HandlerMap* map, HandlerNode* node) {
  guest::StackFrame frame(g.ctx, 112);
  while (!node->is_head) {
    EraseSubtree(g, map, node->right);
    HandlerNode* left = node->left;
    OperatorDelete(g, AddressOf(node));
    node = left;
  }
}

HandlerNode* Leftmost(HandlerNode* node) {
  while (!node->left->is_head) {
    node = node->left;
  }
  return node;
}

HandlerNode* Rightmost(HandlerNode* node) {
  while (!node->right->is_head) {
    node = node->right;
  }
  return node;
}

// The out of range error for erasing the end: the exception built, raised
// and dropped as the original does (it then goes on with the erase).
void EraseEndError(Guest& g, const guest::StackFrame& frame) {
  constexpr uint32_t kMessage = 0x82000D0C;  // "invalid map/set<T> iterator"
  game::RaiseLogicError(g, frame, kMessage);
}

// HandlerMap::Erase(where) (sub_82092148): unlinks the node, rebalances,
// frees it; returns the iterator after it.
HandlerMapIterator EraseInMap(Guest& g, HandlerMap* map, HandlerMapIterator where) {
  guest::StackFrame frame(g.ctx, 224);
  HandlerNode* erased = where.node;
  if (erased->is_head) {
    EraseEndError(g, frame);
  }
  HandlerMapIterator next = where;
  Increment(next);
  HandlerNode* fix;
  HandlerNode* fix_parent;
  HandlerNode* replacement = erased;
  if (erased->left->is_head) {
    fix = erased->right;
  } else if (erased->right->is_head) {
    fix = erased->left;
  } else {
    replacement = next.node;
    fix = replacement->right;
  }

  if (replacement == erased) {
    // At most one child: it takes the erased node's place.
    fix_parent = erased->parent;
    if (!fix->is_head) {
      fix->parent = fix_parent;
    }
    if (map->head->parent.get() == erased) {
      map->head->parent = fix;
    } else if (fix_parent->left.get() == erased) {
      fix_parent->left = fix;
    } else {
      fix_parent->right = fix;
    }
    HandlerNode* head = map->head;
    if (head->left.get() == erased) {
      head->left = fix->is_head ? fix_parent : Leftmost(fix);
    }
    if (head->right.get() == erased) {
      head->right = fix->is_head ? fix_parent : Rightmost(fix);
    }
  } else {
    // Two children: the next node moves into the erased node's place.
    erased->left->parent = replacement;
    replacement->left = erased->left;
    if (replacement == erased->right.get()) {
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
    if (map->head->parent.get() == erased) {
      map->head->parent = replacement;
    } else if (erased->parent->left.get() == erased) {
      erased->parent->left = replacement;
    } else {
      erased->parent->right = replacement;
    }
    replacement->parent = erased->parent;
    const uint8_t color = replacement->color;
    replacement->color = erased->color;
    erased->color = color;
  }

  if (erased->color == HandlerNode::kBlack) {
    // A black node went: recolor and rotate from the fix point up.
    while (fix != map->head->parent.get() && fix->color == HandlerNode::kBlack) {
      if (fix == fix_parent->left.get()) {
        HandlerNode* sibling = fix_parent->right;
        if (sibling->color == HandlerNode::kRed) {
          sibling->color = HandlerNode::kBlack;
          fix_parent->color = HandlerNode::kRed;
          RotateLeft(map, fix_parent);
          sibling = fix_parent->right;
        }
        if (!sibling->is_head) {
          if (sibling->left->color == HandlerNode::kBlack &&
              sibling->right->color == HandlerNode::kBlack) {
            sibling->color = HandlerNode::kRed;
          } else {
            if (sibling->right->color == HandlerNode::kBlack) {
              sibling->left->color = HandlerNode::kBlack;
              sibling->color = HandlerNode::kRed;
              RotateRight(map, sibling);
              sibling = fix_parent->right;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = HandlerNode::kBlack;
            sibling->right->color = HandlerNode::kBlack;
            RotateLeft(map, fix_parent);
            break;
          }
        }
      } else {
        HandlerNode* sibling = fix_parent->left;
        if (sibling->color == HandlerNode::kRed) {
          sibling->color = HandlerNode::kBlack;
          fix_parent->color = HandlerNode::kRed;
          RotateRight(map, fix_parent);
          sibling = fix_parent->left;
        }
        if (!sibling->is_head) {
          if (sibling->right->color == HandlerNode::kBlack &&
              sibling->left->color == HandlerNode::kBlack) {
            sibling->color = HandlerNode::kRed;
          } else {
            if (sibling->left->color == HandlerNode::kBlack) {
              sibling->right->color = HandlerNode::kBlack;
              sibling->color = HandlerNode::kRed;
              RotateLeft(map, sibling);
              sibling = fix_parent->left;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = HandlerNode::kBlack;
            sibling->left->color = HandlerNode::kBlack;
            RotateRight(map, fix_parent);
            break;
          }
        }
      }
      fix = fix_parent;
      fix_parent = fix->parent;
    }
    fix->color = HandlerNode::kBlack;
  }

  OperatorDelete(g, AddressOf(erased));
  if (map->size != 0) {
    map->size -= 1;
  }
  return next;
}

// HandlerMap::InsertNode: a full map raises the length error first, then
// takes the node anyway, as the original does.
HandlerMapIterator InsertNode(Guest& g, HandlerMap* map, bool add_left, HandlerNode* where,
                              uint32_t key, uint32_t delegate) {
  constexpr uint32_t kMapTooLong = 0x82000D28;  // "map/set<T> too long"
  guest::StackFrame frame(g.ctx, 208);
  if (map->size >= HandlerMap::kMaxSize) {
    game::RaiseLogicError(g, frame, kMapTooLong);
  }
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
  static constexpr uint32_t kInsertNFrame = 128;  // InsertN's frame
};
template <>
struct VectorLimits<Request> {
  static constexpr uint32_t kMaxSize = 0x15555555;
  static constexpr uint32_t kInsertNFrame = 160;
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
// MessageVector::Allocate (sub_82118650): a count whose size overflows raises
// std::bad_alloc first, as std::allocator does.
uint32_t AllocateMessages(Guest& g, uint32_t count) {
  return game::AllocateArray(g, count, kElement<u32_be>);
}

uint32_t AllocateElements(Guest& g, MessageVector*, uint32_t count) {
  return AllocateMessages(g, count);
}
uint32_t AllocateElements(Guest& g, RequestVector*, uint32_t count) {
  return game::PtrListAllocateNodes(g, count);  // The same 12 bytes each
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

// Vector::InsertN: a vector that would grow too long raises the length error
// and is left as it was.
template <typename T>
void InsertN(Guest& g, Vector<T>* vector, uint32_t where, uint32_t count, const T& value_in) {
  constexpr uint32_t kSize = kElement<T>;
  const T value = value_in;  // Read first: it may be one of the elements.
  const uint32_t capacity = Capacity(vector);
  if (count == 0) {
    return;
  }
  if (VectorLimits<T>::kMaxSize - Size(vector) < count) {
    guest::StackFrame frame(g.ctx, VectorLimits<T>::kInsertNFrame);  // So the error's sits as it did.
    game::ThrowLengthError(g);  // "vector<T> too long"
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
  HandlerMapIterator* found = At<HandlerMapIterator>(found_at);
  *found = FindInMap(g, map, key);
  if (found->node.get() == map->head.get()) {
    return;
  }
  DeleteAndClear(g, &found->node->delegate.address);  // The delegate released
  *found = EraseInMap(g, map, *found);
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

// RunLoop::~RunLoop: frees the requests, destroys both maps, and leaves the base
// class's vtable.
void DestroyRunLoop(Guest& g, RunLoop* loop) {
  constexpr uint32_t kBaseVtable = 0x82000FC0;
  loop->vtable = RunLoop::kVtable;
  if (loop->requests.first != nullptr) {
    game::memory::OperatorDelete(g, loop->requests.first);  // operator delete
  }
  loop->requests.first = nullptr;
  loop->requests.last = nullptr;
  loop->requests.end = nullptr;
  game::app::HandlerMapDestroy(g, &loop->listeners);
  game::app::HandlerMapDestroy(g, &loop->tick_handlers);
  loop->vtable = kBaseVtable;
}

// RunFramework
uint32_t RunFramework(Guest& g, uint32_t framework) {
  guest::StackFrame frame(g.ctx, 160);
  RunLoop* loop = At<RunLoop>(frame.Local(80));
  ConstructRunLoop(g, loop);
  const uint32_t result = RunApp(g, loop, framework);
  DestroyRunLoop(g, loop);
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
  u32_be tick_key;      // The Users' run-loop tick handler key.
  u32_be listener_key;  // Its listener key.
};
GUEST_SIZE(UsersSetUp, 16);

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
  game::SaveDevicesSetUp save_devices;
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

// The interface `offset` bytes into the object, or 0.
uint32_t InterfaceOf(uint32_t object, uint32_t offset) {
  return object != 0 ? object + offset : 0;
}

// Users::Users's frame: the delegates it hands the run loop.
struct UsersFrame {
  uint8_t linkage[80];
  Delegate on_tick;
  uint8_t unknown_92[4];
  Delegate on_event;
  uint8_t unknown_108[36];
};
GUEST_SIZE(UsersFrame, 144);
GUEST_OFFSET(UsersFrame, on_tick, 80);
GUEST_OFFSET(UsersFrame, on_event, 96);

// Users::Users (sub_82099FE0): its tick handler and listener go on the run
// loop under the set-up's keys, a notification listener is made for sign-in
// changes and invites, and every user record is cleared. The no-listener word
// is set only when the listener can't be made.
void ConstructUsers(Guest& g, game::Users* users, const UsersSetUp* set_up) {
  constexpr uint32_t kVtable = 0x82000F98;
  constexpr uint32_t kUpdate = 0x82099F50;   // Its tick handler.
  constexpr uint32_t kOnEvent = 0x82099CB8;  // Its run-loop listener.
  constexpr uint64_t kSignInAndInviteAreas = 3;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(UsersFrame)));
  UsersFrame* frame = At<UsersFrame>(stack.Local(0));
  users->vtable = kVtable;
  frame->on_tick = {Delegate::kVtable, AddressOf(users), kUpdate};
  users->interface = set_up->service.interface;
  users->tick_key = set_up->tick_key;
  users->listener_key = set_up->listener_key;
  RunLoop* run_loop = set_up->service.run_loop;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &users->tick_key, &frame->on_tick);
  frame->on_event = {Delegate::kVtable, AddressOf(users), kOnEvent};
  frame->on_tick.vtable = Delegate::kBaseVtable;  // Its destructor.
  g.CallVirtual(run_loop, RunLoop::kAddListenerSlot, &users->listener_key, &frame->on_event);
  frame->on_event.vtable = Delegate::kBaseVtable;

  users->listener =
      game::system_library::CreateListener(kSignInAndInviteAreas);  // XNotifyCreateListener
  if (users->listener == 0 || users->listener == 0xFFFFFFFFu) {
    users->no_listener = 1;
  }
  users->count = 0;
  users->online_count = 0;
  for (uint32_t i = 0; i < 4; i++) {
    users->controllers[i] = 0;
    game::UserRecord& record = users->records[i];
    record.signed_in = 0;
    record.id = 0;
    record.online = 0;
    users->online_users[i].record = 0;
    users->online_users[i].user = -1;
  }
  users->sign_in_changed = 0;
  users->invite_accepted = 0;
  users->invite_user = 0;
}

uint32_t CreateUsers(Guest& g, uint32_t set_up) {
  game::Users* users = At<game::Users>(OperatorNew(g, uint32_t(sizeof(game::Users))));
  if (users == nullptr) {
    return 0;
  }
  ConstructUsers(g, users, At<UsersSetUp>(set_up));
  return AddressOf(users);
}

uint32_t CreateSaveDevices(Guest& g, uint32_t set_up, uint32_t setting) {
  const uint32_t object = OperatorNew(g, 116);
  if (object == 0) {
    return 0;
  }
  game::SaveDevicesConstruct(g, At<game::SaveDevices>(object), At<game::SaveDevicesSetUp>(set_up),
                             setting);  // SaveDevices::SaveDevices
  return object;
}

// The worker pool's runtime objects, built by the recompiled library code:
// an event (one handle word), a critical section (28 bytes), a thread (20).
void ConstructEvent(Guest& g, game::GameEvent* event) { game::EventCreate(g, event); }

void ConstructCriticalSection(Guest& g, void* section) {
  game::CriticalSectionInit(g, AddressOf(section));  // CriticalSection::CriticalSection
}

// The pool's job queue (sub_82095470 builds it).
struct JobQueue {
  static constexpr uint32_t kVtable = 0x82000ED4;

  u32_be vtable;
  game::GameEvent event;
  uint8_t critical_section[28];
  game::PtrList jobs;
};
GUEST_SIZE(JobQueue, 48);
GUEST_OFFSET(JobQueue, jobs, 36);

// A worker pool: its threads run the queued jobs. Its interface is at +8.
struct WorkerPool {
  static constexpr uint32_t kVtable = 0x82000F04;
  static constexpr uint32_t kSecondVtable = 0x82000EFC;
  static constexpr uint32_t kInterfaceVtable = 0x82000EE0;
  static constexpr uint32_t kOnMessage = 0x82095210;  // Its run-loop listener.
  static constexpr uint32_t kRunJob = 0x820952A8;     // Its own job's work.

  u32_be vtable;
  u32_be second_vtable;
  u32_be interface_vtable;
  u32_be interface;  // The set-up's.
  u32_be unknown_16;
  u32_be listener_key;
  game::GameEvent event;
  JobQueue queue;
  game::PtrList lists[2];
  game::GameEvent events[2];
  uint8_t critical_sections[2][28];
  game::GameThread threads[4];
  u32_be thread_count;
  u32_be running_workers;  // Workers not waiting for a job (WorkerPool::Run).
  uint8_t unknown_252[4];
  game::app::PoolJob job;
  MemberDelegate job_call;
};
GUEST_SIZE(WorkerPool, 296);
GUEST_OFFSET(WorkerPool, queue, 28);
GUEST_OFFSET(WorkerPool, lists, 76);
GUEST_OFFSET(WorkerPool, events, 100);
GUEST_OFFSET(WorkerPool, critical_sections, 108);
GUEST_OFFSET(WorkerPool, threads, 164);
GUEST_OFFSET(WorkerPool, thread_count, 244);
GUEST_OFFSET(WorkerPool, job, 256);
GUEST_OFFSET(WorkerPool, job_call, 280);

// JobQueue::JobQueue (sub_82095470)
void ConstructJobQueue(Guest& g, JobQueue* queue) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so its callees' frames sit as they did.
  queue->vtable = JobQueue::kVtable;
  ConstructEvent(g, &queue->event);
  ConstructCriticalSection(g, queue->critical_section);
  PtrListConstruct(g, &queue->jobs);
}

// WorkerPool::WorkerPool's frame: the listener delegate it hands the run loop,
// and the word its job's result is copied from (never written).
struct WorkerPoolFrame {
  uint8_t linkage[80];
  u32_be function;  // The member function pointer it builds each delegate from.
  u32_be adjustment;
  uint8_t unknown_88[8];
  MemberDelegate listener;
  uint8_t unknown_112[20];
  u32_be unwritten;
  uint8_t unknown_136[88];
};
GUEST_SIZE(WorkerPoolFrame, 224);
GUEST_OFFSET(WorkerPoolFrame, listener, 96);
GUEST_OFFSET(WorkerPoolFrame, unwritten, 132);

// WorkerPool::WorkerPool (sub_820954C0): registers its listener with the run
// loop, then starts set_up->thread_count threads, each with its pair of words
// from set_up->threads.
void ConstructWorkerPool(Guest& g, WorkerPool* pool, const WorkerPoolSetUp* set_up) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(WorkerPoolFrame)));
  WorkerPoolFrame* frame = At<WorkerPoolFrame>(stack.Local(0));
  pool->vtable = WorkerPool::kVtable;
  pool->second_vtable = WorkerPool::kSecondVtable;
  pool->interface_vtable = WorkerPool::kInterfaceVtable;
  pool->interface = set_up->service.interface;
  pool->unknown_16 = set_up->unknown_8;
  pool->listener_key = set_up->unknown_12;
  ConstructEvent(g, &pool->event);
  ConstructJobQueue(g, &pool->queue);
  for (game::PtrList& list : pool->lists) {
    PtrListConstruct(g, &list);
  }
  for (game::GameEvent& event : pool->events) {
    ConstructEvent(g, &event);
  }
  for (auto& section : pool->critical_sections) {
    ConstructCriticalSection(g, section);
  }
  for (game::GameThread& thread : pool->threads) {
    game::ThreadConstruct(&thread);
  }

  pool->running_workers = 0;
  game::app::PoolJob& job = pool->job;
  job.vtable = game::app::PoolJob::kVtable;
  job.second_vtable = game::app::PoolJob::kSecondVtable;
  job.unknown_8 = 0;
  job.state = 0;
  job.unknown_16 = 0;
  job.unknown_17 = 1;
  job.unknown_18 = 0;
  pool->job_call = {MemberDelegate::kVtable, 0, 0, 0};

  frame->function = WorkerPool::kOnMessage;
  frame->adjustment = 0;
  frame->listener = {MemberDelegate::kVtable, AddressOf(pool), WorkerPool::kOnMessage, 0};
  g.CallVirtual(set_up->service.run_loop.get(), RunLoop::kAddListenerSlot,
                &pool->listener_key, &frame->listener);

  pool->thread_count = set_up->thread_count;
  frame->function = WorkerPool::kRunJob;
  job.unknown_8 = 0;
  job.state = 0;
  job.unknown_16 = 0;
  job.unknown_17 = 1;
  job.unknown_18 = 0;
  job.result = frame->unwritten;
  frame->listener.vtable = MemberDelegate::kBaseVtable;  // Its destructor.
  pool->job_call.object = AddressOf(pool);
  pool->job_call.function = WorkerPool::kRunJob;
  pool->job_call.adjustment = 0;
  for (int32_t i = 0; i < int32_t(pool->thread_count); i++) {
    const uint32_t words = set_up->threads + 8 * uint32_t(i);
    game::ThreadBegin(g, &pool->threads[i], AddressOf(pool), At<u32_be>(words), At<u32_be>(words + 4));
  }
}

uint32_t CreateWorkerPool(Guest& g, uint32_t set_up) {
  guest::StackFrame frame(g.ctx, 96);  // WorkerPool::Create's, so the constructor's frame sits as it did.
  WorkerPool* pool = At<WorkerPool>(OperatorNew(g, uint32_t(sizeof(WorkerPool))));
  if (pool == nullptr) {
    return 0;
  }
  ConstructWorkerPool(g, pool, At<WorkerPoolSetUp>(set_up));
  return AddressOf(&pool->interface_vtable);
}

// The framework's graphics service: a job on the worker pool and three
// run-loop handlers.
struct GraphicsService {
  static constexpr uint32_t kVtable = 0x82000F18;
  static constexpr uint32_t kRunJob = 0x82096818;
  static constexpr uint32_t kOnTick3 = 0x82096828;   // Tick handler 3.
  static constexpr uint32_t kOnTick20 = 0x82096838;  // Tick handler 20.
  static constexpr uint32_t kOnMessage = 0x82096808;  // Listener 8.

  u32_be vtable;
  u32_be interface;  // The set-up's: slot 1 gives the worker pool.
  game::app::PoolJob job;
  Delegate job_call;
};
GUEST_SIZE(GraphicsService, 44);
GUEST_OFFSET(GraphicsService, job, 8);
GUEST_OFFSET(GraphicsService, job_call, 32);

// GraphicsService::GraphicsService's frame: the handler key and the delegates
// it hands the run loop, and the word its job's result is copied from (never
// written).
struct GraphicsServiceFrame {
  uint8_t linkage[80];
  u32_be key;
  uint8_t unknown_84[4];
  Delegate on_tick_3;
  uint8_t unknown_100[4];
  Delegate on_tick_20;
  uint8_t unknown_116[4];
  Delegate on_message;
  uint8_t unknown_132[32];
  u32_be unwritten;
  uint8_t unknown_168[56];
};
GUEST_SIZE(GraphicsServiceFrame, 224);
GUEST_OFFSET(GraphicsServiceFrame, on_tick_3, 88);
GUEST_OFFSET(GraphicsServiceFrame, on_tick_20, 104);
GUEST_OFFSET(GraphicsServiceFrame, on_message, 120);
GUEST_OFFSET(GraphicsServiceFrame, unwritten, 164);

// GraphicsService::GraphicsService (sub_82098B60): queues its job on the
// worker pool and waits for it, then adds tick handlers 3 and 20 and
// listener 8.
void ConstructGraphicsService(Guest& g, GraphicsService* service, const ServiceSetUp* set_up) {
  constexpr uint32_t kGetPoolSlot = 1;
  constexpr uint32_t kAddJobSlot = 1;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(GraphicsServiceFrame)));
  GraphicsServiceFrame* frame = At<GraphicsServiceFrame>(stack.Local(0));
  service->vtable = GraphicsService::kVtable;
  service->interface = set_up->interface;
  game::app::PoolJob& job = service->job;
  job.vtable = game::app::PoolJob::kVtable;
  job.second_vtable = game::app::PoolJob::kSecondVtable;
  job.unknown_8 = 0;
  job.state = 0;
  job.unknown_16 = 0;
  job.unknown_17 = 1;
  job.unknown_18 = 0;
  job.result = frame->unwritten;
  service->job_call = {Delegate::kVtable, AddressOf(service), GraphicsService::kRunJob};
  const uint32_t pool = g.CallVirtual(At<void>(service->interface), kGetPoolSlot);
  g.CallVirtual(At<void>(pool), kAddJobSlot, &job, 1u);
  JobWait(g, &job);

  RunLoop* run_loop = set_up->run_loop;
  frame->on_tick_3 = {Delegate::kVtable, AddressOf(service), GraphicsService::kOnTick3};
  frame->key = 3;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_tick_3);
  frame->on_tick_20 = {Delegate::kVtable, AddressOf(service), GraphicsService::kOnTick20};
  frame->on_tick_3.vtable = Delegate::kBaseVtable;  // Its destructor.
  frame->key = 20;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_tick_20);
  frame->on_tick_20.vtable = Delegate::kBaseVtable;
  frame->on_message = {Delegate::kVtable, AddressOf(service), GraphicsService::kOnMessage};
  frame->key = 8;
  g.CallVirtual(run_loop, RunLoop::kAddListenerSlot, &frame->key, &frame->on_message);
}

// GraphicsService's deleting destructor (sub_82098D18): its job's and
// delegate's vtables back to their bases' (the job's second vtable through
// its two bases), freed with flag 1. Returns the service.
uint32_t DeleteGraphicsService(Guest& g, GraphicsService* service, uint32_t flags) {
  constexpr uint32_t kJobBaseVtable = 0x82000EB0;
  constexpr uint32_t kJobSecondBaseVtable = 0x82000BB8;
  constexpr uint32_t kJobSecondRootVtable = 0x82000AB8;
  service->vtable = GraphicsService::kVtable;
  service->job_call.vtable = Delegate::kBaseVtable;
  service->job.second_vtable = kJobSecondBaseVtable;
  service->job.second_vtable = kJobSecondRootVtable;
  service->job.vtable = kJobBaseVtable;
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(service));
  }
  return AddressOf(service);
}

// The framework's render service, the scene (80 bytes, vtable 0x82000F34,
// Scene::Scene sub_82098FC0): a command list and the render queue the
// frame's draws are recorded into. Its destructor (sub_82098D90): its three
// parts torn down (the render queue at +64 and the device part at +8 by
// their destructors), its vtable back to the base's. The callees take the
// caller's other registers as they are.
struct RenderService {
  static constexpr uint32_t kVtable = 0x82000F34;

  u32_be vtable;
  u32_be interface;  // The set-up's: slot 1 gives the renderer.
  game::CommandList device;
  game::RenderQueue queue;
};
GUEST_SIZE(RenderService, 80);
GUEST_OFFSET(RenderService, device, 8);
GUEST_OFFSET(RenderService, queue, 64);

void DestroyRenderService(Guest& g, RenderService* service) {
  service->vtable = RenderService::kVtable;
  game::FreeDrawBlocks(g);
  RenderQueueDestruct(g, &service->queue);  // RenderQueue::~RenderQueue
  game::CommandListRelease(g, &service->device);
  service->vtable = Delegate::kBaseVtable;
}

uint32_t ConstructFrameDriver(Guest& g, uint32_t driver, const ServiceSetUp* set_up);

uint32_t CreateFrameDriver(Guest& g, uint32_t set_up) {
  constexpr uint32_t kFrameDriverBytes = 400;
  const uint32_t driver = OperatorNew(g, kFrameDriverBytes);
  if (driver == 0) {
    return 0;
  }
  return InterfaceOf(ConstructFrameDriver(g, driver, At<ServiceSetUp>(set_up)), 20);
}

// Scene::Scene's frame: the device word and the delegates it hands on.
struct RenderServiceFrame {
  uint8_t linkage[80];
  u32_be device;
  u32_be key;
  Delegate on_draw;
  uint8_t unknown_100[4];
  Delegate on_tick;
  uint8_t unknown_116[4];
  Delegate on_event;
  uint8_t unknown_132[60];
};
GUEST_SIZE(RenderServiceFrame, 192);
GUEST_OFFSET(RenderServiceFrame, key, 84);
GUEST_OFFSET(RenderServiceFrame, on_draw, 88);
GUEST_OFFSET(RenderServiceFrame, on_tick, 104);
GUEST_OFFSET(RenderServiceFrame, on_event, 120);

// Scene::Scene (sub_82098FC0): builds its command list (512,000 slots) and
// render queue with the display's device held, makes them the game's
// current list and queue (also the 2D draws'), sets up the draw work memory
// (2 MB, 16,384 vertices) and the primitive declaration, then adds its draw
// as frame driver listener 1, its update as tick handler 18 and its event
// listener as listener 5. The last delegate's vtable is left as it was.
void ConstructRenderService(Guest& g, RenderService* service, const ServiceSetUp* set_up) {
  constexpr uint32_t kGetFrameDriverSlot = 1;  // The interface's frame driver.
  constexpr uint32_t kGetDisplaySlot = 3;      // The frame driver's video output.
  constexpr uint32_t kAddFrameListenerSlot = 1;
  // The game's 512,000 hold its 16 models; --draw_distance can draw four times as many.
  constexpr uint32_t kCommandListSlots = 1536000;
  constexpr uint32_t kDrawWorkBytes = 0x200000;
  constexpr uint32_t kDrawWorkVertices = 16384;
  constexpr uint32_t kDraw = 0x82098E68;     // Scene::Draw
  constexpr uint32_t kUpdate = 0x82098DF0;   // Scene::Update
  constexpr uint32_t kOnEvent = 0x82098ED0;  // RenderService::OnEvent
  constexpr uint32_t kCommandListHolder = 0x8296DD78;
  constexpr uint32_t kRenderQueueHolder = 0x8296DD7C;
  constexpr uint32_t kCommandListHolder2 = 0x82973038;
  constexpr uint32_t kRenderQueueHolder2 = 0x82973034;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(RenderServiceFrame)));
  RenderServiceFrame* frame = At<RenderServiceFrame>(stack.Local(0));
  service->vtable = RenderService::kVtable;
  game::CommandListConstruct(&service->device);
  RenderQueueConstruct(g, &service->queue);
  service->interface = set_up->interface;
  const uint32_t frame_driver = g.CallVirtual(At<void>(service->interface), kGetFrameDriverSlot);
  game::DisplaySettings* display =
      At<game::DisplaySettings>(g.CallVirtual(At<void>(frame_driver), kGetDisplaySlot));
  frame->device = game::VideoOutputLockDevice(g, display);
  game::CommandListInit(g, &service->device, kCommandListSlots);
  g.CallVirtual(&service->queue, game::RenderQueueClassSlots::kInit, uint32_t(frame->device));
  game::FlatDrawSet(guest::AddressOf(&service->queue), guest::AddressOf(&service->device));  // FlatDraw::Set
  game::DrawGlobalsInit(g, kDrawWorkBytes, kDrawWorkVertices);
  *At<u32_be>(kCommandListHolder) = AddressOf(&service->device);
  *At<u32_be>(kRenderQueueHolder) = AddressOf(&service->queue);
  game::PrimitiveDeclInit(g);
  *At<u32_be>(kCommandListHolder2) = AddressOf(&service->device);
  *At<u32_be>(kRenderQueueHolder2) = AddressOf(&service->queue);
  game::VideoOutputUnlockDevice(g, display, &frame->device);

  frame->on_draw = {Delegate::kVtable, AddressOf(service), kDraw};
  frame->key = 1;
  const uint32_t listeners = g.CallVirtual(At<void>(service->interface), kGetFrameDriverSlot);
  g.CallVirtual(At<void>(listeners), kAddFrameListenerSlot, &frame->key, &frame->on_draw);
  frame->on_draw.vtable = Delegate::kBaseVtable;  // Its destructor.
  frame->on_tick = {Delegate::kVtable, AddressOf(service), kUpdate};
  frame->key = 18;
  RunLoop* run_loop = set_up->run_loop;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_tick);
  frame->on_tick.vtable = Delegate::kBaseVtable;
  frame->on_event = {Delegate::kVtable, AddressOf(service), kOnEvent};
  frame->key = 5;
  g.CallVirtual(run_loop, RunLoop::kAddListenerSlot, &frame->key, &frame->on_event);
}

uint32_t CreateScene(Guest& g, uint32_t set_up) {
  RenderService* service = At<RenderService>(OperatorNew(g, uint32_t(sizeof(RenderService))));
  if (service == nullptr) {
    return 0;
  }
  ConstructRenderService(g, service, At<ServiceSetUp>(set_up));
  return AddressOf(service);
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
  u32_be font_size;
  u32_be font_block;  // The debug font's file, kept for the debug output.
};
GUEST_SIZE(DebugText, 52);
GUEST_OFFSET(DebugText, job, 8);
GUEST_OFFSET(DebugText, call, 32);
constexpr uint32_t kDebugTextInstance = 0x8265CD60;

// DebugText::DebugText (sub_82090F78): hands its job to the worker pool
// (slot 1, AddJob, with 1).
// The job's result word is copied from the original's 160-byte frame (+100),
// a word it never writes; the job's slot 1 sets it later.
void ConstructDebugText(Guest& g, DebugText* text, const DebugTextSetUp* set_up) {
  constexpr uint32_t kAddJobSlot = 1;
  constexpr uint32_t kFrameBytes = 160;  // DebugText::DebugText's.
  constexpr uint32_t kUnwrittenWord = 100;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  text->vtable = DebugText::kVtable;
  text->interface = set_up->interface;
  text->job.vtable = game::app::PoolJob::kVtable;
  text->job.second_vtable = game::app::PoolJob::kSecondVtable;
  text->job.unknown_8 = 0;
  text->job.state = 0;
  text->job.unknown_16 = 0;
  text->job.unknown_17 = 1;
  text->job.unknown_18 = 0;
  text->job.result = *At<u32_be>(frame.Local(kUnwrittenWord));
  text->call.vtable = game::app::Delegate::kVtable;
  text->call.object = AddressOf(text);
  text->call.function = DebugText::kDraw;
  text->font_block = 0;
  *At<u32_be>(kDebugTextInstance) = AddressOf(text);
  g.CallVirtual(At<void>(set_up->worker_pool), kAddJobSlot, &text->job, 1u);
}

uint32_t CreateDebugText(Guest& g, uint32_t set_up) {
  guest::StackFrame frame(g.ctx, 96);  // DebugText::Create's, so the constructor's frame sits as it did.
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
  game::FreeDuePendingFrees(g);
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
  frame->users.tick_key = 0;
  frame->users.listener_key = 0;
  framework->users = CreateUsers(g, AddressOf(&frame->users));

  frame->save_devices.run_loop = AddressOf(loop);
  frame->save_devices.framework = framework->InterfaceAt(56);
  frame->save_devices.tick_key = 1;
  frame->save_devices.listener_key = 1;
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
  framework->input = AddressOf(game::InputCreate(g, reinterpret_cast<const game::InputSetUp*>(&frame->input)));

  frame->debug_text.interface = framework->InterfaceAt(20);
  frame->debug_text.worker_pool = framework->worker_pool;
  framework->debug_text = CreateDebugText(g, AddressOf(&frame->debug_text));

  frame->graphics = {loop, framework->InterfaceAt(52)};
  GraphicsService* graphics = At<GraphicsService>(OperatorNew(g, uint32_t(sizeof(GraphicsService))));
  if (graphics != nullptr) {
    ConstructGraphicsService(g, graphics, &frame->graphics);
  }
  framework->graphics = AddressOf(graphics);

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

// GraphicsService's deleting destructor: r3 the service, r4 the flags.
extern "C" GUEST_FUNC(sub_82098D18) {
  SBX_FRAMEWORK_FALLBACK(sub_82098D18)
  ctx.r3.u64 = DeleteGraphicsService(g, At<GraphicsService>(ctx.r3.u32), ctx.r4.u32);
}

// The render service's destructor (probably): r3 the service.
extern "C" GUEST_FUNC(sub_82098D90) {
  SBX_FRAMEWORK_FALLBACK(sub_82098D90)
  DestroyRenderService(g, At<RenderService>(ctx.r3.u32));
}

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

// main: the start-up calls it (argc and argv unused).
uint32_t game::app::GameMain(Guest& g) { return Main(g); }

extern "C" GUEST_FUNC(sub_82090108) {
  SBX_FRAMEWORK_FALLBACK(sub_82090108)
  ctx.r3.u64 = game::app::GameMain(g);
}

// The framework holder's destructor
extern "C" GUEST_FUNC(sub_820903E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820903E0)
  ctx.r3.u64 = DestroyFrameworkHolder(g, guest::At<u32_be>(ctx.r3.u32));
}

// std::copy_backward of requests: r5 where the copies end.
extern "C" GUEST_FUNC(sub_82091E28) {
  SBX_FRAMEWORK_FALLBACK(sub_82091E28)
  ctx.r3.u64 = CopyRequestsBackward(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Framework::Start (slot 2)
extern "C" GUEST_FUNC(sub_82090340) {
  SBX_FRAMEWORK_FALLBACK(sub_82090340)
  constexpr uint32_t kAppStartSlot = 9;
  g.CallVirtual(At<void>(At<Framework>(ctx.r3.u32)->app), kAppStartSlot);
}

// Framework::OnTick: r4 the run loop.
extern "C" GUEST_FUNC(sub_82090358) {
  SBX_FRAMEWORK_FALLBACK(sub_82090358)
  FrameworkOnTick(g, At<Framework>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32));
}

// RunFrameworkAt: r3 the holder.
extern "C" GUEST_FUNC(sub_82090408) {
  SBX_FRAMEWORK_FALLBACK(sub_82090408)
  ctx.r3.u64 = RunFramework(g, *At<u32_be>(ctx.r3.u32));
}

// Framework::Framework
extern "C" GUEST_FUNC(sub_82090500) {
  SBX_FRAMEWORK_FALLBACK(sub_82090500)
  ConstructFramework(At<Framework>(ctx.r3.u32));
}

// Framework::Create: r3 the holder.
extern "C" GUEST_FUNC(sub_82090A88) {
  SBX_FRAMEWORK_FALLBACK(sub_82090A88)
  const uint32_t holder = ctx.r3.u32;
  CreateFramework(g, At<u32_be>(holder));
  ctx.r3.u64 = holder;
}

// Framework::Init (slot 1): r4 the run loop.
extern "C" GUEST_FUNC(sub_82090B48) {
  SBX_FRAMEWORK_FALLBACK(sub_82090B48)
  ctx.r3.u64 = InitFramework(g, At<Framework>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32));
}

// DebugText::SetPosition (slot 2): r4, r5 the x and y words' addresses.
// Leaves r3, r4 and r11 as the original does; callers may read them.
extern "C" GUEST_FUNC(sub_82091120) {
  SBX_FRAMEWORK_FALLBACK(sub_82091120)
  const uint32_t x = *At<u32_be>(ctx.r4.u32);
  const uint32_t y = *At<u32_be>(ctx.r5.u32);
  SetDebugFontPosition(x, y);
  ctx.r3.u64 = x;
  ctx.r4.u64 = y;
  ctx.r11.u64 = kDebugFontPosition;
}

// DebugFont::Init: r3 the font's loaded XPR file.
extern "C" GUEST_FUNC(sub_825718D8) {
  SBX_FRAMEWORK_FALLBACK(sub_825718D8)
  ctx.r3.u64 = DebugFontInit(g, ctx.r3.u32);
}

// DebugFont::SetSortKey: r3 the key.
extern "C" GUEST_FUNC(sub_825719C8) {
  SBX_FRAMEWORK_FALLBACK(sub_825719C8)
  TheDebugFont()->sort_key = ctx.r3.u32;
}

// DebugFont::AddGlyph: f1, f2 the pen, r7 the character.
extern "C" GUEST_FUNC(sub_825719D8) {
  SBX_FRAMEWORK_FALLBACK(sub_825719D8)
  ctx.fpscr.disableFlushMode();
  DebugFontAddGlyph(ctx.f1.f64, ctx.f2.f64, ctx.r7.u32);
}

// DebugFont::EndText: r3 the command list, r4 the render queue.
extern "C" GUEST_FUNC(sub_82571B20) {
  SBX_FRAMEWORK_FALLBACK(sub_82571B20)
  DebugFontEndText(g, At<game::CommandList>(ctx.r3.u32), At<void>(ctx.r4.u32));
}

// DebugFont::DeleteTexture
extern "C" GUEST_FUNC(sub_82571BE0) {
  SBX_FRAMEWORK_FALLBACK(sub_82571BE0)
  DebugFontDeleteTexture(g);
}

// DebugFont::BeginText: r3 the command list, r5 the text; 1 when begun.
extern "C" GUEST_FUNC(sub_82571C38) {
  SBX_FRAMEWORK_FALLBACK(sub_82571C38)
  ctx.r3.u64 = DebugFontBeginText(g, At<game::CommandList>(ctx.r3.u32), At<char>(ctx.r5.u32)) ? 1 : 0;
}

// DebugFont::Print: r3 the command list, r4 the render queue, r5 the format,
// r6 to r10 the first arguments, stored in the caller's argument area as the
// original does (the rest follow them there). Nothing without Init.
void game::app::DebugFontPrint(Guest& g, uint32_t list, uint32_t queue, uint32_t format) {
  PPCContext& ctx = g.ctx;
  const uint32_t arguments = ctx.r1.u32 + 40;
  const PPCRegister* registers[] = {&ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (uint32_t i = 0; i < 5; i++) {
    *At<guest::be<uint64_t>>(arguments + 8 * i) = registers[i]->u64;
  }
  if (*At<uint8_t>(kDebugFontEnabled) == 0) {
    return;
  }
  const uint32_t lock = AddressOf(TheDebugFont()->lock);
  guest::StackFrame frame(ctx, 2208);
  game::CriticalSectionEnter(g, lock);  // Lock
  const uint32_t text = frame.Local(96);
  *At<u32_be>(frame.Local(80)) = arguments;  // The va_list.
  game::crt::FormatToBuffer(g, text, format, arguments);  // vsprintf
  DebugFontDraw(g, At<game::CommandList>(list), At<void>(queue), text);
  game::kernel::LeaveCriticalSection(g, lock);  // Unlock
}

extern "C" GUEST_FUNC(sub_82571F28) {
  SBX_FRAMEWORK_FALLBACK(sub_82571F28)
  game::app::DebugFontPrint(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// DebugFont::SetPosition: r3, r4 x, y.
extern "C" GUEST_FUNC(sub_82571988) {
  SBX_FRAMEWORK_FALLBACK(sub_82571988)
  SetDebugFontPosition(ctx.r3.u32, ctx.r4.u32);
  ctx.r11.u64 = kDebugFontPosition;
}

// The factories: r3 the set-up block.
// DebugText::DebugText: r4 its set-up.
extern "C" GUEST_FUNC(sub_82090F78) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F78)
  const uint32_t text = ctx.r3.u32;
  ConstructDebugText(g, At<DebugText>(text), At<DebugTextSetUp>(ctx.r4.u32));
  ctx.r3.u64 = text;
}

extern "C" GUEST_FUNC(sub_82091230) {  // DebugText::Create
  SBX_FRAMEWORK_FALLBACK(sub_82091230)
  ctx.r3.u64 = CreateDebugText(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820934C8) {  // FrameDriver::Create
  SBX_FRAMEWORK_FALLBACK(sub_820934C8)
  ctx.r3.u64 = CreateFrameDriver(g, ctx.r3.u32);
}

// JobQueue::JobQueue, WorkerPool::WorkerPool, GraphicsService::GraphicsService:
// each returns the object.
extern "C" GUEST_FUNC(sub_82095470) {
  SBX_FRAMEWORK_FALLBACK(sub_82095470)
  const uint32_t queue = ctx.r3.u32;
  ConstructJobQueue(g, At<JobQueue>(queue));
  ctx.r3.u64 = queue;
}

extern "C" GUEST_FUNC(sub_820954C0) {
  SBX_FRAMEWORK_FALLBACK(sub_820954C0)
  const uint32_t pool = ctx.r3.u32;
  ConstructWorkerPool(g, At<WorkerPool>(pool), At<WorkerPoolSetUp>(ctx.r4.u32));
  ctx.r3.u64 = pool;
}

extern "C" GUEST_FUNC(sub_82098B60) {
  SBX_FRAMEWORK_FALLBACK(sub_82098B60)
  const uint32_t service = ctx.r3.u32;
  ConstructGraphicsService(g, At<GraphicsService>(service), At<ServiceSetUp>(ctx.r4.u32));
  ctx.r3.u64 = service;
}

extern "C" GUEST_FUNC(sub_82095BC0) {  // WorkerPool::Create
  SBX_FRAMEWORK_FALLBACK(sub_82095BC0)
  ctx.r3.u64 = CreateWorkerPool(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82099198) {  // Scene::Create
  SBX_FRAMEWORK_FALLBACK(sub_82099198)
  ctx.r3.u64 = CreateScene(g, ctx.r3.u32);
}

// FrameDriver::Init, Scene::Scene and Users::Users: r4 the set-up; each
// returns the object.
extern "C" GUEST_FUNC(sub_82093280) {
  SBX_FRAMEWORK_FALLBACK(sub_82093280)
  ctx.r3.u64 = ConstructFrameDriver(g, ctx.r3.u32, At<ServiceSetUp>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82098FC0) {
  SBX_FRAMEWORK_FALLBACK(sub_82098FC0)
  const uint32_t service = ctx.r3.u32;
  ConstructRenderService(g, At<RenderService>(service), At<ServiceSetUp>(ctx.r4.u32));
  ctx.r3.u64 = service;
}

extern "C" GUEST_FUNC(sub_82099FE0) {
  SBX_FRAMEWORK_FALLBACK(sub_82099FE0)
  const uint32_t users = ctx.r3.u32;
  ConstructUsers(g, At<game::Users>(users), At<UsersSetUp>(ctx.r4.u32));
  ctx.r3.u64 = users;
}

extern "C" GUEST_FUNC(sub_8209A130) {  // Users::Create
  SBX_FRAMEWORK_FALLBACK(sub_8209A130)
  ctx.r3.u64 = CreateUsers(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820A65F0) {  // SaveDevices::Create: r4 a setting.
  SBX_FRAMEWORK_FALLBACK(sub_820A65F0)
  ctx.r3.u64 = CreateSaveDevices(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820950E0) {  // App::Create
  SBX_FRAMEWORK_FALLBACK(sub_820950E0)
  ctx.r3.u64 = CreateApp(g, ctx.r3.u32);
}

// FrameStart::OnTick (slot 0)
extern "C" GUEST_FUNC(sub_82093520) {
  SBX_FRAMEWORK_FALLBACK(sub_82093520)
  FrameStartOnTick(g, At<FrameStart>(ctx.r3.u32));
}

// FrameStart::FrameStart: r4 the set-up block.
extern "C" GUEST_FUNC(sub_82093638) {
  SBX_FRAMEWORK_FALLBACK(sub_82093638)
  FrameStart* start = At<FrameStart>(ctx.r3.u32);
  ConstructFrameStart(g, start, At<ServiceSetUp>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(start);
}

// The frame start's delegates' targets: slot 0 or 1, other registers passed
// on.
extern "C" GUEST_FUNC(sub_82096818) {
  SBX_FRAMEWORK_FALLBACK(sub_82096818)
  g.CallVirtual(At<void>(ctx.r3.u32), 0);
}

extern "C" GUEST_FUNC(sub_82096828) {
  SBX_FRAMEWORK_FALLBACK(sub_82096828)
  g.CallVirtual(At<void>(ctx.r3.u32), 1);
}

// The pool makers' constructors: r4 a framework interface.
extern "C" GUEST_FUNC(sub_820AC800) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC800)
  PoolMaker* maker = At<PoolMaker>(ctx.r3.u32);
  ConstructPoolMaker(g, maker, PoolMaker::kVtable, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(maker);
}

extern "C" GUEST_FUNC(sub_820AC8B0) {  // PoolMaker::PoolMaker
  SBX_FRAMEWORK_FALLBACK(sub_820AC8B0)
  PoolMaker* maker = At<PoolMaker>(ctx.r3.u32);
  ConstructPoolMaker(g, maker, PoolMaker::kVtable2, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(maker);
}

// --- The run loop ---

// RunLoop::RunLoop
extern "C" GUEST_FUNC(sub_8209AAC0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AAC0)
  RunLoop* loop = At<RunLoop>(ctx.r3.u32);
  ConstructRunLoop(g, loop);
  ctx.r3.u64 = AddressOf(loop);
}

// RunFramework
extern "C" GUEST_FUNC(sub_8209ACB8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209ACB8)
  ctx.r3.u64 = RunFramework(g, ctx.r3.u32);
}

// App::Run: r4 the framework.
extern "C" GUEST_FUNC(sub_8209A8F0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A8F0)
  ctx.r3.u64 = RunApp(g, At<RunLoop>(ctx.r3.u32), ctx.r4.u32);
}

// TickHandler::Invoke (sub_8209A1C0). Called from the frame state diff's
// wrapper.
void game::app::TickHandlerInvoke(Guest& g, uint32_t loop, uint32_t delegate) {
  g.CallVirtual(At<void>(delegate), Delegate::kInvokeSlot, loop);
}

// ForEachTickHandler: r3 the result, r4 / r5 the range, r6 the functor
// (function, object).
extern "C" GUEST_FUNC(sub_8209A400) {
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
extern "C" GUEST_FUNC(sub_8209A530) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A530)
  const uint32_t result = ctx.r3.u32;
  const uint64_t functor_word = ctx.r6.u64;
  const Functor functor{uint32_t(functor_word >> 32), uint32_t(functor_word)};
  ForEachRequest(g, Element(ctx.r4), Element(ctx.r5), functor);
  *At<guest::be<uint64_t>>(result) = functor_word;
  ctx.r3.u64 = result;
}

// RunLoop::ApplyRequest: r4 the type and key, r5 the delegate (high word).
extern "C" GUEST_FUNC(sub_8209A6C8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A6C8)
  ApplyRunLoopRequest(g, At<RunLoop>(ctx.r3.u32), uint32_t(ctx.r4.u64 >> 32), Element(ctx.r4),
                      uint32_t(ctx.r5.u64 >> 32));
}

// RunLoop::AddTickHandler and AddListener (slots 2 and 1): r4 the key's
// address, r5 the delegate.
extern "C" GUEST_FUNC(sub_8209AB78) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AB78)
  QueueAdd(g, At<RunLoop>(ctx.r3.u32), 0, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8209AC18) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AC18)
  QueueAdd(g, At<RunLoop>(ctx.r3.u32), 2, At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

// --- The handler maps ---

// HandlerMap::AllocateNodes
extern "C" GUEST_FUNC(sub_8209A330) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A330)
  ctx.r3.u64 = AddressOf(AllocateNodes(g, ctx.r3.u32));
}

// HandlerMap::NewHead
extern "C" GUEST_FUNC(sub_8209A4D0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A4D0)
  ctx.r3.u64 = AddressOf(NewHead(g));
}

// HandlerMap::HandlerMap: returns its head.
extern "C" GUEST_FUNC(sub_8209A5F8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A5F8)
  ctx.r3.u64 = AddressOf(ConstructMap(g, At<HandlerMap>(ctx.r3.u32)));
}

// HandlerMap::NewNode: r4 left, r5 parent, r6 right, r7 the value's
// address, r8 the color.
extern "C" GUEST_FUNC(sub_82093A58) {
  SBX_FRAMEWORK_FALLBACK(sub_82093A58)
  const u32_be* value = At<u32_be>(ctx.r7.u32);
  ctx.r3.u64 = AddressOf(NewNode(g, At<HandlerNode>(ctx.r4.u32), At<HandlerNode>(ctx.r5.u32),
                                 At<HandlerNode>(ctx.r6.u32), value[0], value[1],
                                 uint8_t(ctx.r8.u32)));
}

// HandlerMap::Iterator::operator++ and operator--
extern "C" GUEST_FUNC(sub_8209A240) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A240)
  Increment(*At<HandlerMapIterator>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82091BE8) {
  SBX_FRAMEWORK_FALLBACK(sub_82091BE8)
  Decrement(*At<HandlerMapIterator>(ctx.r3.u32));
}

// HandlerMap::RotateRight and RotateLeft: r4 the node.
extern "C" GUEST_FUNC(sub_820938E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820938E0)
  RotateRight(At<HandlerMap>(ctx.r3.u32), At<HandlerNode>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820939F0) {
  SBX_FRAMEWORK_FALLBACK(sub_820939F0)
  RotateLeft(At<HandlerMap>(ctx.r3.u32), At<HandlerNode>(ctx.r4.u32));
}

// HandlerMap::InsertNode: r3 the result, r4 the map, r5 low byte add on the
// left, r6 where, r7 the value's address.
extern "C" GUEST_FUNC(sub_82092548) {
  SBX_FRAMEWORK_FALLBACK(sub_82092548)
  HandlerMap* map = At<HandlerMap>(ctx.r4.u32);
  const uint32_t result = ctx.r3.u32;
  const u32_be* value = At<u32_be>(ctx.r7.u32);
  *At<HandlerMapIterator>(result) = InsertNode(g, map, (ctx.r5.u32 & 0xFF) != 0,
                                               At<HandlerNode>(ctx.r6.u32), value[0], value[1]);
  ctx.r3.u64 = result;
}

// HandlerMap::Insert: r3 the result, r4 the map, r5 the value's address.
extern "C" GUEST_FUNC(sub_82092888) {
  SBX_FRAMEWORK_FALLBACK(sub_82092888)
  HandlerMap* map = At<HandlerMap>(ctx.r4.u32);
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
extern "C" GUEST_FUNC(sub_82091D48) {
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

// Vector::InsertN: r4 where, r5 the count, r6 the value's address.
extern "C" GUEST_FUNC(sub_82092A08) {  // RequestVector::InsertN
  SBX_FRAMEWORK_FALLBACK(sub_82092A08)
  InsertN(g, At<RequestVector>(ctx.r3.u32), Element(ctx.r4), ctx.r5.u32, *At<Request>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_82093EE0) {  // MessageVector::InsertN
  SBX_FRAMEWORK_FALLBACK(sub_82093EE0)
  InsertN(g, At<MessageVector>(ctx.r3.u32), Element(ctx.r4), ctx.r5.u32, *At<u32_be>(ctx.r6.u32));
}

// Vector::Insert: r3 the result, r4 the vector, r5 where, r6 the value's
// address.
extern "C" GUEST_FUNC(sub_82092F30) {  // RequestVector::Insert
  SBX_FRAMEWORK_FALLBACK(sub_82092F30)
  const uint32_t result = ctx.r3.u32;
  *At<VectorIterator<Request>>(result) =
      Insert(g, At<RequestVector>(ctx.r4.u32), Element(ctx.r5), *At<Request>(ctx.r6.u32));
  ctx.r3.u64 = result;
}

extern "C" GUEST_FUNC(sub_82094728) {  // MessageVector::Insert
  SBX_FRAMEWORK_FALLBACK(sub_82094728)
  const uint32_t result = ctx.r3.u32;
  *At<VectorIterator<u32_be>>(result) =
      Insert(g, At<MessageVector>(ctx.r4.u32), Element(ctx.r5), *At<u32_be>(ctx.r6.u32));
  ctx.r3.u64 = result;
}

// Vector::PushBack: r4 the value's address.
extern "C" GUEST_FUNC(sub_820930D0) {  // RequestVector::PushBack
  SBX_FRAMEWORK_FALLBACK(sub_820930D0)
  PushBack(g, At<RequestVector>(ctx.r3.u32), *At<Request>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82094B08) {  // MessageVector::PushBack
  SBX_FRAMEWORK_FALLBACK(sub_82094B08)
  PushBack(g, At<MessageVector>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// Vector::Erase: r3 the result, r4 the vector, r5 / r6 the range.
extern "C" GUEST_FUNC(sub_82093D70) {  // RequestVector::Erase
  SBX_FRAMEWORK_FALLBACK(sub_82093D70)
  Erase(At<RequestVector>(ctx.r4.u32), Element(ctx.r5), Element(ctx.r6));
  *At<guest::be<uint64_t>>(ctx.r3.u32) = ctx.r5.u64;
}

extern "C" GUEST_FUNC(sub_82093CE8) {  // MessageVector::Erase
  SBX_FRAMEWORK_FALLBACK(sub_82093CE8)
  Erase(At<MessageVector>(ctx.r4.u32), Element(ctx.r5), Element(ctx.r6));
  *At<guest::be<uint64_t>>(ctx.r3.u32) = ctx.r5.u64;
}

// Vector::Clear
extern "C" GUEST_FUNC(sub_82093E78) {  // RequestVector::Clear
  SBX_FRAMEWORK_FALLBACK(sub_82093E78)
  Clear(At<RequestVector>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82093E10) {  // MessageVector::Clear
  SBX_FRAMEWORK_FALLBACK(sub_82093E10)
  Clear(At<MessageVector>(ctx.r3.u32));
}

// MessageVector::Allocate: r3 the count.
uint32_t game::app::AllocateMessageWords(Guest& g,
                                         uint32_t count) { return AllocateMessages(g, count); }

extern "C" GUEST_FUNC(sub_82118650) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = game::app::AllocateMessageWords(g, ctx.r3.u32);
}

// RunLoop::~RunLoop
extern "C" GUEST_FUNC(sub_8209A870) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A870)
  DestroyRunLoop(g, At<RunLoop>(ctx.r3.u32));
}

// --- Teardown: the framework, its services' bases, the run loop's slots ---

namespace {

// A deleting destructor that only puts `vtable` back (an interface or base
// class with nothing to release): freed with bit 0 of the flags.
uint32_t DeleteWithVtable(Guest& g, uint32_t object, uint32_t vtable, uint32_t flags) {
  *At<u32_be>(object) = vtable;
  if ((flags & 1) != 0) {
    OperatorDelete(g, object);
  }
  return object;
}

// The base vtables Framework::~Framework leaves in its interfaces.
constexpr uint32_t kFrameworkBaseVtables[16] = {
    0x82000A28, 0x82000A40, 0x82000AB8, 0x82000A40, 0x82000A40, 0x82000AC0,
    0x82000A44, 0x82000A68, 0x82000A7C, 0x82000A8C, 0x82000AB8, 0x82000AB8,
    0x82000AB8, 0x82000A7C, 0x82000AB8, 0x82000A40,
};

// Framework::~Framework (sub_820906C0): the services are released by
// ShutDown first; this only leaves the base classes' vtables.
void DestroyFramework(Framework* framework) {
  for (int i = 0; i < 16; i++) {
    framework->interfaces[i] = kFrameworkBaseVtables[i];
  }
}

uint32_t DeleteFramework(Guest& g, Framework* framework, uint32_t flags) {
  DestroyFramework(framework);
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(framework));
  }
  return AddressOf(framework);
}

// Deletes the service in `slot` (its virtual 0, freed) and clears the slot.
void ReleaseService(Guest& g, u32_be* slot) {
  DeleteAndClear(g, slot);
}

// The frame start's deleting destructor is its slot 2 (sub_820904B0).
void ReleaseFrameStart(Guest& g, u32_be* slot) {
  constexpr uint32_t kDeleteSlot = 2;
  if (*slot != 0) {
    g.CallVirtual(At<void>(*slot), kDeleteSlot, 1u);
    *slot = 0;
  }
}

// Framework::ShutDown (slot 3): every service released, the app first.
void ShutDownFramework(Guest& g, Framework* framework) {
  ReleaseService(g, &framework->app);
  ReleaseService(g, &framework->pool_maker);
  ReleaseService(g, &framework->pool_maker_2);
  ReleaseService(g, &framework->unknown_96[1]);
  ReleaseService(g, &framework->unknown_96[0]);
  ReleaseService(g, &framework->unknown_96[2]);
  ReleaseService(g, &framework->input);
  ReleaseService(g, &framework->debug_text);
  ReleaseService(g, &framework->scene);
  ReleaseService(g, &framework->frame_driver);
  ReleaseService(g, &framework->worker_pool_2);
  ReleaseService(g, &framework->worker_pool);
  DeleteAndClear(g, &framework->graphics, kGraphicsDeleteSlot);
  ReleaseFrameStart(g, &framework->frame_start);
  ReleaseService(g, &framework->save_devices);
  ReleaseService(g, &framework->users);
}

// MemberDelegate::Clone (slot 2): 0 when there's no memory.
uint32_t CloneMemberDelegate(Guest& g, const MemberDelegate* delegate) {
  MemberDelegate* copy = At<MemberDelegate>(OperatorNew(g, uint32_t(sizeof(MemberDelegate))));
  if (copy == nullptr) {
    return 0;
  }
  copy->vtable = MemberDelegate::kVtable;
  copy->object = delegate->object;
  copy->function = delegate->function;
  copy->adjustment = delegate->adjustment;
  return AddressOf(copy);
}

// --- The debug text ---

// DebugText::~DebugText: drops the debug output, the instance pointer and its
// buffer, and leaves the bases' vtables.
void DestroyDebugText(Guest& g, DebugText* text) {
  constexpr uint32_t kJobBaseVtable = 0x82000EB0;
  constexpr uint32_t kJobSecondBaseVtable = 0x82000AB8;
  constexpr uint32_t kBaseVtable = 0x82000A7C;
  text->vtable = DebugText::kVtable;
  DebugFontDeleteTexture(g);
  *At<u32_be>(kDebugTextInstance) = 0;
  if (text->font_block != 0) {
    game::memory::OperatorDeleteArray(g, uint32_t(text->font_block));  // free
    text->font_block = 0;
  }
  text->call.vtable = Delegate::kBaseVtable;
  text->job.second_vtable = kJobSecondBaseVtable;
  text->job.vtable = kJobBaseVtable;
  text->vtable = kBaseVtable;
}

// DebugText::Print (slot 1): printf to the debug output, once the text's job
// has started (state 3). The arguments after the format are in the caller's
// argument area, where the adapter put them.
void PrintDebugText(Guest& g, DebugText* text, uint32_t format, uint32_t arguments) {
  constexpr uint32_t kFrameBytes = 2176;
  constexpr uint32_t kBufferOffset = 96;
  constexpr uint32_t kGetServiceSlot = 2;
  constexpr uint32_t kOutputSlot = 1;
  constexpr uint32_t kTargetSlot = 2;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  if (text->job.state != 3) {
    return;
  }
  void* interface = At<void>(text->interface);
  const uint32_t output =
      g.CallVirtual(At<void>(g.CallVirtual(interface, kGetServiceSlot)), kOutputSlot);
  const uint32_t target =
      g.CallVirtual(At<void>(g.CallVirtual(interface, kGetServiceSlot)), kTargetSlot);
  const uint32_t buffer = frame.Local(kBufferOffset);
  *At<u32_be>(frame.Local(80)) = arguments;  // The va_list.
  game::crt::FormatToBuffer(g, buffer, format, arguments);  // vsprintf
  game::app::DebugFontPrint(g, output, target, buffer);  // Writes it out.
}

// --- The frame start ---

// FrameStart::OnEvent (slot 1): on event 1 (quit) it takes its tick handler
// (key 4) and listener (key 2) off the run loop.
void FrameStartOnEvent(Guest& g, RunLoop* loop, const u32_be* event) {
  if (*event != 1) {
    return;
  }
  guest::StackFrame frame(g.ctx, 112);
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = FrameStart::kTickKey;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, key);
  *key = FrameStart::kListenerKey;
  g.CallVirtual(loop, RunLoop::kRemoveListenerSlot, key);
}

// --- The worker pool's job queue ---

// JobQueue::~JobQueue
void DestroyJobQueue(Guest& g, JobQueue* queue) {
  constexpr uint32_t kBaseVtable = 0x82000AC0;
  queue->vtable = JobQueue::kVtable;
  game::ListClear(g, &queue->jobs);  // List::Clear
  OperatorDelete(g, queue->jobs.head.address);
  queue->jobs.head = nullptr;
  game::crt::EmptyFunction();  // CriticalSection::~CriticalSection
  game::EventClose(g, &queue->event);
  queue->vtable = kBaseVtable;
}

// JobQueue::Pop (slot 2): waits for a job and takes the first.
uint32_t PopJob(Guest& g, JobQueue* queue) {
  guest::StackFrame frame(g.ctx, 128);
  void* section = queue->critical_section;
  game::CriticalSectionEnter(g, AddressOf(section));  // EnterCriticalSection
  while (queue->jobs.size == 0) {
    game::kernel::LeaveCriticalSection(g, AddressOf(section));  // LeaveCriticalSection
    u32_be* timeout = At<u32_be>(frame.Local(80));
    *timeout = 0xFFFFFFFFu;
    game::EventWait(g, &queue->event, timeout);  // forever
    game::CriticalSectionEnter(g, AddressOf(section));
  }
  game::PtrListNode* first = queue->jobs.head->next;
  const uint32_t job = first->value;
  PtrListIterator where;
  where.list = &queue->jobs;
  where.node = first;
  game::PtrListErase(g, At<PtrListIterator>(frame.Local(80)), &queue->jobs, where);  // PtrList::Erase
  game::kernel::LeaveCriticalSection(g, AddressOf(section));
  return job;
}

// JobQueue::Remove (sub_82095838): takes the job off the queue; true if it
// was there. The original's search never steps past the first job: with
// another job first it spins (rereading both words) as the original does.
bool RemoveQueuedJob(Guest& g, JobQueue* queue, const u32_be* job) {
  constexpr uint32_t kLock = 80;
  constexpr uint32_t kEraseResult = 96;
  guest::StackFrame frame(g.ctx, 128);
  game::ScopedLockConstruct(g, At<game::ScopedLock>(frame.Local(kLock)), AddressOf(queue->critical_section));  // ScopedLock::ScopedLock
  PtrList* jobs = &queue->jobs;
  PtrListNode* first = jobs->head->next;
  if (first != jobs->head.get()) {
    while (ReadWordAgain(job) != ReadWordAgain(&first->value)) {
    }
  }
  const bool found = first != jobs->head.get();
  if (found) {
    EraseListNode(g, frame.Local(kEraseResult), jobs, first);
  }
  game::ScopedLockDestruct(g, At<game::ScopedLock>(frame.Local(kLock)));  // ScopedLock::~ScopedLock
  return found;
}

// WorkerPool::Cancel (its interface's slot 3, sub_82095A08): threaded (mode
// 0) the job is taken off the queue, skipped (its slot 4) and the threads
// woken; mode 1 only skips it. The original keeps the job in its caller's
// argument area (r4's word) and hands the queue that word's address.
constexpr uint32_t kWorkerPoolMode = 0x825F02F0;
void CancelJob(Guest& g, WorkerPool* pool, uint32_t job, uint32_t job_word) {
  const int32_t mode = int32_t(uint32_t(*At<u32_be>(kWorkerPoolMode)));
  guest::StackFrame frame(g.ctx, 112);
  if (mode == 0) {
    *At<u32_be>(job_word) = job;
    RemoveQueuedJob(g, &pool->queue, At<u32_be>(job_word));
    g.CallVirtual(At<void>(job), PoolJobSlots::kSkip);
    game::EventSignal(g, &pool->event);
  } else if (mode == 1) {
    g.CallVirtual(At<void>(job), PoolJobSlots::kSkip);
  }
}

// JobQueue::RemoveIf: the jobs `predicate` (called with the address of the
// list's value) answers true for, or all of them for no predicate.
void RemoveJobsIf(Guest& g, JobQueue* queue, uint32_t predicate) {
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t lock = frame.Local(80);
  const uint32_t result = frame.Local(96);
  game::ScopedLockConstruct(g, At<game::ScopedLock>(lock), AddressOf(queue->critical_section));  // ScopedLock::ScopedLock
  game::PtrList* jobs = &queue->jobs;
  if (predicate == 0) {
    PtrListIterator first;
    first.list = jobs;
    first.node = jobs->head->next;
    PtrListIterator last;
    last.list = jobs;
    last.node = jobs->head;
    *At<PtrListIterator>(result) = EraseListRange(g, jobs, first, last);
  } else {
    game::PtrListNode* node = jobs->head->next;
    while (node != jobs->head.get()) {
      if ((g.CallAddress(predicate, &node->value) & 0xFF) != 0) {
        PtrListIterator where;
        where.list = jobs;
        where.node = node;
        game::PtrListErase(g, At<PtrListIterator>(result), jobs, where);  // PtrList::Erase
        node = At<game::PtrListIterator>(result)->node;
      } else {
        node = node->next;
      }
    }
  }
  game::ScopedLockDestruct(g, At<game::ScopedLock>(lock));  // ScopedLock::~ScopedLock
}

// std::find over a PtrList range: the first node from `first` to `last`
// whose value is *value (reread at each node).
game::PtrListNode* FindJob(game::PtrListNode* first, game::PtrListNode* last,
                           const u32_be* value) {
  game::PtrListNode* node = first;
  while (node != last && node->value != *value) {
    node = node->next;
  }
  return node;
}

// --- The handler maps ---

// HandlerMap::Clear (sub_8209A3A8): every node freed, the head left linked
// to itself.
void ClearMap(Guest& g, HandlerMap* map) {
  EraseSubtree(g, map, map->head->parent);
  map->head->parent = map->head;
  map->size = 0;
  map->head->left = map->head;
  map->head->right = map->head;
}

// HandlerMap::Erase(first, last) (sub_82092780): the whole map at once, else
// node by node (sub_82092148). Returns where `last` is.
HandlerMapIterator EraseRange(Guest& g, HandlerMap* map, HandlerMapIterator first,
                              HandlerMapIterator last) {
  guest::StackFrame frame(g.ctx, 144);
  HandlerNode* head = map->head;
  if (first.node.get() == head->left.get() && last.node.get() == head) {
    ClearMap(g, map);
    HandlerMapIterator begin;
    begin.map = map;
    begin.node = map->head->left;
    return begin;
  }
  while (first.node.get() != last.node.get()) {
    const HandlerMapIterator erased = first;
    Increment(first);
    EraseInMap(g, map, erased);
  }
  return first;
}

}  // namespace

// HandlerMap::~HandlerMap (sub_82092998)
void game::app::HandlerMapDestroy(Guest& g, HandlerMap* map) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so EraseRange's sits as it did.
  HandlerMapIterator first;
  first.map = map;
  first.node = map->head->left;
  HandlerMapIterator last;
  last.map = map;
  last.node = map->head;
  EraseRange(g, map, first, last);
  OperatorDelete(g, map->head.address);
  map->head = nullptr;
  map->size = 0;
}

namespace {

// HandlerMap::LowerBound (sub_8209A598): the map and the first node not
// below *key.
HandlerMapIterator LowerBound(Guest& g, HandlerMap* map, const u32_be* key) {
  HandlerMapIterator it;
  it.map = map;
  it.node = LowerBoundNode(map, *key);
  return it;
}

// --- The run loop ---

// RunLoop's removals (slots 3 and 4): queued as requests 3 and 1. The
// request's delegate word is the original's stack word, never written.
void QueueRemove(Guest& g, RunLoop* loop, uint32_t type, const u32_be* key) {
  guest::StackFrame frame(g.ctx, 112);
  Request* request = At<Request>(frame.Local(80));
  request->key = *key;
  request->type = type;
  game::app::RequestsPushBack(g, &loop->requests, *request);
}

// RunLoop::SendEvent (slot 7): kept at +44, then each listener's Invoke
// with the loop and the event's address.
void SendEvent(Guest& g, RunLoop* loop, const u32_be* event) {
  loop->unknown_44 = *event;
  HandlerMapIterator it;
  it.map = &loop->listeners;
  it.node = loop->listeners.head->left;
  HandlerNode* last = loop->listeners.head;
  while (it.node.get() != last) {
    g.CallVirtual(it.node->delegate.get(), Delegate::kInvokeSlot, loop, &loop->unknown_44);
    Increment(it);
  }
}

}  // namespace

// The base classes' deleting destructors: r4 the flags; return r3.
#define SBX_FRAMEWORK_DELETE_WITH_VTABLE(name, vtable)                     \
  extern "C" GUEST_FUNC(name) {                                            \
    SBX_FRAMEWORK_FALLBACK(name)                                           \
    ctx.r3.u64 = DeleteWithVtable(g, ctx.r3.u32, vtable, ctx.r4.u32);      \
  }

SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82090148, 0x82000A28)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82090190, 0x82000A40)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_820901D8, 0x82000A44)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82090220, 0x82000A68)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82090268, 0x82000A7C)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_820902B0, 0x82000A8C)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_820902F8, 0x82000AB8)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82098B18, Delegate::kBaseVtable)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_8209A178, 0x82000FC0)  // The run loop's base.
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_820935F0, FrameStart::kVtable)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82093710, 0x82000D90)
SBX_FRAMEWORK_DELETE_WITH_VTABLE(sub_82093758, 0x82000DC0)

#undef SBX_FRAMEWORK_DELETE_WITH_VTABLE

// The framework's interfaces' getters, as above.
SBX_FRAMEWORK_THUNK(sub_820908C8, 4, 64)
SBX_FRAMEWORK_THUNK(sub_820908E0, 8, 64)
SBX_FRAMEWORK_THUNK(sub_820908F8, 12, 68)
SBX_FRAMEWORK_THUNK(sub_82090918, 12, 48)
SBX_FRAMEWORK_THUNK(sub_82090930, 12, 76)
SBX_FRAMEWORK_THUNK(sub_82090950, 20, 68)
SBX_FRAMEWORK_THUNK(sub_82090958, 4, 60)
SBX_FRAMEWORK_THUNK(sub_82090960, 20, 48)
SBX_FRAMEWORK_THUNK(sub_82090978, 4, 80)
SBX_FRAMEWORK_THUNK(sub_82090980, 24, 68)
SBX_FRAMEWORK_THUNK(sub_82090988, 8, 60)
SBX_FRAMEWORK_THUNK(sub_82090990, 24, 48)
SBX_FRAMEWORK_THUNK(sub_82090998, 8, 68)
SBX_FRAMEWORK_THUNK(sub_820909A8, 20, 92)
SBX_FRAMEWORK_THUNK(sub_820909D0, 12, 80)

// Framework::~Framework, and its deleting destructor (slot 0) with the
// interfaces' thunks: r3 `adjust` bytes into the framework, r4 the flags.
extern "C" GUEST_FUNC(sub_820906C0) {
  SBX_FRAMEWORK_FALLBACK(sub_820906C0)
  DestroyFramework(At<Framework>(ctx.r3.u32));
}

#define SBX_FRAMEWORK_DELETE(name, adjust)                                              \
  extern "C" GUEST_FUNC(name) {                                                         \
    SBX_FRAMEWORK_FALLBACK(name)                                                        \
    ctx.r3.u64 = DeleteFramework(g, At<Framework>(ctx.r3.u32 - (adjust)), ctx.r4.u32);  \
  }

SBX_FRAMEWORK_DELETE(sub_82090860, 0)
SBX_FRAMEWORK_DELETE(sub_820909C0, 4)
SBX_FRAMEWORK_DELETE(sub_820908B0, 8)
SBX_FRAMEWORK_DELETE(sub_820908D0, 12)
SBX_FRAMEWORK_DELETE(sub_820908E8, 16)
SBX_FRAMEWORK_DELETE(sub_82090920, 20)
SBX_FRAMEWORK_DELETE(sub_82090940, 24)
SBX_FRAMEWORK_DELETE(sub_82090968, 28)
SBX_FRAMEWORK_DELETE(sub_820909A0, 32)
SBX_FRAMEWORK_DELETE(sub_820909C8, 36)
SBX_FRAMEWORK_DELETE(sub_820908C0, 40)
SBX_FRAMEWORK_DELETE(sub_820908D8, 44)
SBX_FRAMEWORK_DELETE(sub_820908F0, 48)
SBX_FRAMEWORK_DELETE(sub_82090928, 52)
SBX_FRAMEWORK_DELETE(sub_82090948, 56)
SBX_FRAMEWORK_DELETE(sub_82090970, 60)

#undef SBX_FRAMEWORK_DELETE

// Framework::ShutDown (slot 3): r4 the run loop, unused.
extern "C" GUEST_FUNC(sub_820909E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820909E0)
  ShutDownFramework(g, At<Framework>(ctx.r3.u32));
}

// Releases the frame start in the slot at r3.
extern "C" GUEST_FUNC(sub_820904B0) {
  SBX_FRAMEWORK_FALLBACK(sub_820904B0)
  ReleaseFrameStart(g, At<u32_be>(ctx.r3.u32));
}

// MemberDelegate::Clone (slot 2)
extern "C" GUEST_FUNC(sub_82090AD8) {
  SBX_FRAMEWORK_FALLBACK(sub_82090AD8)
  ctx.r3.u64 = CloneMemberDelegate(g, At<MemberDelegate>(ctx.r3.u32));
}

// DebugText::Print (slot 1): r4 the format, r5 to r10 the first arguments.
// They're stored in the caller's argument area as the original does, and
// the rest follow them there.
extern "C" GUEST_FUNC(sub_82091058) {
  SBX_FRAMEWORK_FALLBACK(sub_82091058)
  const uint32_t arguments = ctx.r1.u32 + 32;
  const PPCRegister* registers[] = {&ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (uint32_t i = 0; i < 6; i++) {
    *At<guest::be<uint64_t>>(arguments + 8 * i) = registers[i]->u64;
  }
  PrintDebugText(g, At<DebugText>(ctx.r3.u32), ctx.r4.u32, arguments);
}

// DebugText::~DebugText, and its deleting destructor (slot 0).
extern "C" GUEST_FUNC(sub_82091140) {
  SBX_FRAMEWORK_FALLBACK(sub_82091140)
  DestroyDebugText(g, At<DebugText>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820911E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820911E0)
  const uint32_t text = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyDebugText(g, At<DebugText>(text));
  if ((flags & 1) != 0) {
    OperatorDelete(g, text);
  }
  ctx.r3.u64 = text;
}

// FrameStart::OnEvent (slot 1): r4 the run loop, r5 the event's address.
extern "C" GUEST_FUNC(sub_82093578) {
  SBX_FRAMEWORK_FALLBACK(sub_82093578)
  FrameStartOnEvent(g, At<RunLoop>(ctx.r4.u32), At<u32_be>(ctx.r5.u32));
}

// JobQueue::~JobQueue, and its deleting destructor (slot 0).
extern "C" GUEST_FUNC(sub_820952F8) {
  SBX_FRAMEWORK_FALLBACK(sub_820952F8)
  DestroyJobQueue(g, At<JobQueue>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82095370) {
  SBX_FRAMEWORK_FALLBACK(sub_82095370)
  const uint32_t queue = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyJobQueue(g, At<JobQueue>(queue));
  if ((flags & 1) != 0) {
    OperatorDelete(g, queue);
  }
  ctx.r3.u64 = queue;
}

// JobQueue::Pop (slot 2)
extern "C" GUEST_FUNC(sub_820953C0) {
  SBX_FRAMEWORK_FALLBACK(sub_820953C0)
  ctx.r3.u64 = PopJob(g, At<JobQueue>(ctx.r3.u32));
}

// WorkerPool::Cancel: r3 the pool's interface (+8), r4 the job.
extern "C" GUEST_FUNC(sub_82095A08) {
  SBX_FRAMEWORK_FALLBACK(sub_82095A08)
  constexpr uint32_t kInterfaceOffset = 8;
  constexpr uint32_t kJobWord = 28;  // r4's word in the caller's argument area.
  CancelJob(g, At<WorkerPool>(ctx.r3.u32 - kInterfaceOffset), ctx.r4.u32, ctx.r1.u32 + kJobWord);
}

// JobQueue::RemoveIf: r3 the queue, r4 the predicate (0: all).
extern "C" GUEST_FUNC(sub_82095A98) {
  SBX_FRAMEWORK_FALLBACK(sub_82095A98)
  RemoveJobsIf(g, At<JobQueue>(ctx.r3.u32), ctx.r4.u32);
}

// std::find over the jobs: r3 the result, r4 and r5 the range (list in the
// high word, node in the low), r6 the value's address.
extern "C" GUEST_FUNC(sub_82095C18) {
  SBX_FRAMEWORK_FALLBACK(sub_82095C18)
  game::PtrListIterator* result = At<game::PtrListIterator>(ctx.r3.u32);
  game::PtrListNode* found = FindJob(At<game::PtrListNode>(Element(ctx.r4)),
                                     At<game::PtrListNode>(Element(ctx.r5)),
                                     At<u32_be>(ctx.r6.u32));
  result->list.address = uint32_t(ctx.r4.u64 >> 32);
  result->node = found;
  ctx.r3.u64 = AddressOf(result);
}

// HandlerMap::Erase(first, last): r3 the result, r4 the map, r5 and r6 the
// range (map in the high word, node in the low).
extern "C" GUEST_FUNC(sub_82092780) {
  SBX_FRAMEWORK_FALLBACK(sub_82092780)
  HandlerMapIterator* result = At<HandlerMapIterator>(ctx.r3.u32);
  HandlerMapIterator first;
  first.map.address = uint32_t(ctx.r5.u64 >> 32);
  first.node.address = Element(ctx.r5);
  HandlerMapIterator last;
  last.map.address = uint32_t(ctx.r6.u64 >> 32);
  last.node.address = Element(ctx.r6);
  *result = EraseRange(g, At<HandlerMap>(ctx.r4.u32), first, last);
  ctx.r3.u64 = AddressOf(result);
}

// HandlerMap::~HandlerMap
extern "C" GUEST_FUNC(sub_82092998) {
  SBX_FRAMEWORK_FALLBACK(sub_82092998)
  game::app::HandlerMapDestroy(g, At<HandlerMap>(ctx.r3.u32));
}

// HandlerMap::Clear
extern "C" GUEST_FUNC(sub_8209A3A8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A3A8)
  ClearMap(g, At<HandlerMap>(ctx.r3.u32));
}

// HandlerMap::LowerBound: r3 the result, r4 the map, r5 the key's address.
extern "C" GUEST_FUNC(sub_8209A598) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A598)
  HandlerMapIterator* result = At<HandlerMapIterator>(ctx.r3.u32);
  *result = LowerBound(g, At<HandlerMap>(ctx.r4.u32), At<u32_be>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(result);
}

// RunLoop::OnListener: the functor SendEvent's for_each calls, r4 the key
// and the listener's delegate.
extern "C" GUEST_FUNC(sub_8209A200) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A200)
  RunLoop* loop = At<RunLoop>(ctx.r3.u32);
  g.CallVirtual(At<void>(Element(ctx.r4)), Delegate::kInvokeSlot, loop, &loop->unknown_44);
}

// RunLoop::SendEvent (slot 7): r4 the event's address.
extern "C" GUEST_FUNC(sub_8209A650) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A650)
  SendEvent(g, At<RunLoop>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// RunLoop's deleting destructor (slot 0).
extern "C" GUEST_FUNC(sub_8209AB28) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AB28)
  const uint32_t loop = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyRunLoop(g, At<RunLoop>(loop));
  if ((flags & 1) != 0) {
    OperatorDelete(g, loop);
  }
  ctx.r3.u64 = loop;
}

// RunLoop::RemoveTickHandler (slot 4) and RemoveListener (slot 3): r4 the
// key's address.
extern "C" GUEST_FUNC(sub_8209ABD8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209ABD8)
  QueueRemove(g, At<RunLoop>(ctx.r3.u32), 1, At<u32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8209AC78) {
  SBX_FRAMEWORK_FALLBACK(sub_8209AC78)
  QueueRemove(g, At<RunLoop>(ctx.r3.u32), 3, At<u32_be>(ctx.r4.u32));
}

// --- The worker pool: posting, waiting, skipping, its load, teardown ---

namespace {

// The worker pool's interfaces: +4 the owner (slot 1 waits for a job to come
// back), +8 the services' (slots 1 to 6).
constexpr uint32_t kPoolOwnerOffset = 4;

// The pool's lists, their locks and events, by what the code does with them:
// the pending jobs the threads take, the done jobs they hand back.
PtrList& PendingJobs(WorkerPool* pool) { return pool->lists[0]; }
PtrList& DoneJobs(WorkerPool* pool) { return pool->lists[1]; }
void* PendingLock(WorkerPool* pool) { return pool->critical_sections[0]; }
void* DoneLock(WorkerPool* pool) { return pool->critical_sections[1]; }
game::GameEvent* PendingEvent(WorkerPool* pool) { return &pool->events[0]; }
game::GameEvent* DoneEvent(WorkerPool* pool) { return &pool->events[1]; }

void EnterLock(Guest& g, void* section) { game::CriticalSectionEnter(g, AddressOf(section)); }  // EnterCriticalSection
void LeaveLock(Guest& g, void* section) {
  game::kernel::LeaveCriticalSection(g, AddressOf(section));
}  // LeaveCriticalSection
void SignalEvent(Guest& g, game::GameEvent* event) { game::EventSignal(g, event); }

int32_t WorkerPoolMode() { return int32_t(uint32_t(*At<u32_be>(kWorkerPoolMode))); }

// JobQueue::Push (slot 1, sub_82095EB8): the job at the queue's end, then its
// event signaled.
void PushJob(Guest& g, JobQueue* queue, const u32_be* job) {
  guest::StackFrame frame(g.ctx, 128);
  EnterLock(g, queue->critical_section);
  game::PtrListInsert(g, &queue->jobs, queue->jobs.head, *job);
  LeaveLock(g, queue->critical_section);
  SignalEvent(g, &queue->event);
}

// WorkerPool::Post (interface slot 1, sub_82095F10): threaded (mode 0) the
// job goes on the queue; mode 1 tells the job (its slot 1, with the pool's
// owner interface and `wait`), lists it as pending and wakes a thread. The
// original keeps the job in its caller's argument area (r4's word) and hands
// the queue that word's address.
void PostJob(Guest& g, WorkerPool* pool, uint32_t job, uint32_t wait, uint32_t job_word) {
  constexpr uint32_t kPushSlot = 1;
  guest::StackFrame frame(g.ctx, 112);
  const int32_t mode = WorkerPoolMode();
  *At<u32_be>(job_word) = job;
  if (mode == 0) {
    g.CallVirtual(&pool->queue, kPushSlot, job_word);
  } else if (mode == 1) {
    const uint32_t owner = pool != nullptr ? AddressOf(pool) + kPoolOwnerOffset : 0;
    g.CallVirtual(At<void>(job), PoolJobSlots::kPosted, owner, wait);
    EnterLock(g, PendingLock(pool));
    game::PtrListInsert(g, &PendingJobs(pool), PendingJobs(pool).head, *At<u32_be>(job_word));
    SignalEvent(g, PendingEvent(pool));
    LeaveLock(g, PendingLock(pool));
  }
}

// WorkerPool::WaitForJob (owner slot 1, sub_82095CF0): sleeps on the done
// event until the job is on the done list, then takes it off. The job is
// kept and searched for at its word in the caller's argument area.
void WaitForJob(Guest& g, WorkerPool* pool, uint32_t job, uint32_t job_word) {
  constexpr uint32_t kTimeout = 80;
  constexpr uint32_t kEraseResult = 104;
  guest::StackFrame frame(g.ctx, 176);
  *At<u32_be>(job_word) = job;
  PtrList* done = &DoneJobs(pool);
  for (;;) {
    EnterLock(g, DoneLock(pool));
    while (done->size == 0) {
      LeaveLock(g, DoneLock(pool));
      u32_be* timeout = At<u32_be>(frame.Local(kTimeout));
      *timeout = 0xFFFFFFFFu;
      game::EventWait(g, DoneEvent(pool), timeout);  // forever
      EnterLock(g, DoneLock(pool));
    }
    PtrListNode* found = FindJob(done->head->next, done->head, At<u32_be>(job_word));
    if (found != done->head.get()) {
      EraseListNode(g, frame.Local(kEraseResult), done, found);
      LeaveLock(g, DoneLock(pool));
      return;
    }
    LeaveLock(g, DoneLock(pool));
  }
}



// RemoveJobsIf's predicate when the pool skips all (sub_820951D8): the job's
// slot 4 (Skip); answers true so it's taken off.
bool SkipQueuedJob(Guest& g, const u32_be* job) {
  guest::StackFrame frame(g.ctx, 96);
  g.CallVirtual(At<void>(*job), PoolJobSlots::kSkip);
  return true;
}

// std::for_each over a job list (sub_82095C90): `function` called with each
// value from `first` to `last`.
void ForEachJob(Guest& g, PtrListNode* first, PtrListNode* last, uint32_t function) {
  guest::StackFrame frame(g.ctx, 112);
  for (PtrListNode* node = first; node != last; node = node->next) {
    g.CallAddress(function, uint32_t(node->value));
  }
}

constexpr uint32_t kSkipQueuedJob = 0x820951D8;
constexpr uint32_t kCallVirtual4 = 0x82095798;  // A job's Skip, a pool task's Run.

// WorkerPool::SkipAll (interface slot 2, sub_82095DF0): mode 0 skips and
// drops every queued job and wakes the threads; mode 1 skips every pending
// job (each one's slot 4) and leaves them listed.
void SkipAllJobs(Guest& g, WorkerPool* pool) {
  guest::StackFrame frame(g.ctx, 128);
  const int32_t mode = WorkerPoolMode();
  if (mode == 0) {
    RemoveJobsIf(g, &pool->queue, kSkipQueuedJob);
    SignalEvent(g, &pool->event);
  } else if (mode == 1) {
    EnterLock(g, PendingLock(pool));
    ForEachJob(g, PendingJobs(pool).head->next, PendingJobs(pool).head, kCallVirtual4);
    LeaveLock(g, PendingLock(pool));
  }
}

// WorkerPool::IsBusy (interface slot 4)
bool PoolIsBusy(const WorkerPool* pool) { return int32_t(uint32_t(pool->running_workers)) > 0; }

// The pool's load (interface slots 5 and 6): reset under the pending lock,
// and read as a share of a 60 Hz tick per thread.
guest::f32_be& PoolLoad(WorkerPool* pool) {
  return *reinterpret_cast<guest::f32_be*>(pool->unknown_252);
}

void ResetPoolLoad(Guest& g, WorkerPool* pool) {
  guest::StackFrame frame(g.ctx, 112);
  EnterLock(g, PendingLock(pool));
  PoolLoad(pool) = 0.0f;
  LeaveLock(g, PendingLock(pool));
}

float PoolLoadPerThread(WorkerPool* pool) {
  constexpr float kTicksPerSecond = 60.0f;  // 0x82000F0C
  const float threads = float(int32_t(uint32_t(pool->thread_count)));
  return float(PoolLoad(pool)) / threads * kTicksPerSecond;
}

// The running workers' count, changed the way the game's threads change it
// (one atomic step on the guest word, as its reserved load and conditional
// store do).
void AddRunningWorkers(WorkerPool* pool, int32_t step) {
  auto* word = reinterpret_cast<uint32_t*>(&pool->running_workers);
  uint32_t seen = __atomic_load_n(word, __ATOMIC_SEQ_CST);
  for (;;) {
    const uint32_t value = std::byteswap(uint32_t(int32_t(std::byteswap(seen)) + step));
    if (__atomic_compare_exchange_n(word, &seen, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
      return;
    }
  }
}

// WorkerPool::Run (virtual 1, sub_82095FD8): a worker thread's body. Mode 0
// runs the queue's jobs until it's empty (each told the stack event as its
// worker; the pool's event signaled after each starts, the stack event after
// each ends). Mode 1 loops for good: it waits for a pending job, takes it
// (adding the time since the last one was taken to the pool's load), runs it
// unless skipped, and lists it as done; a null job ends the thread.
void WorkerRun(Guest& g, WorkerPool* pool) {
  constexpr uint32_t kPopSlot = 2;
  constexpr uint32_t kStartedSlot = 2;
  constexpr uint32_t kFinishedSlot = 3;
  constexpr uint32_t kRunSlot = 5;
  constexpr uint32_t kIsSkippedSlot = 6;
  constexpr uint32_t kWord = 80;  // The event (mode 0); the wait's timeout (mode 1).
  constexpr uint32_t kEraseResult = 104;
  constexpr uint32_t kStopwatch = 112;
  guest::StackFrame frame(g.ctx, 240);
  const int32_t mode = WorkerPoolMode();
  if (mode == 0) {
    game::GameEvent* done = At<game::GameEvent>(frame.Local(kWord));
    game::EventCreate(g, done);
    auto pop = [&] {
      const uint32_t job = g.CallVirtual(&pool->queue, kPopSlot);
      pool->running_workers = pool->running_workers + 1;
      return job;
    };
    for (uint32_t job = pop(); job != 0; job = pop()) {
      void* object = At<void>(job);
      g.CallVirtual(object, kStartedSlot, done);
      SignalEvent(g, &pool->event);
      g.CallVirtual(object, kRunSlot);
      g.CallVirtual(object, kFinishedSlot);
      SignalEvent(g, done);
      pool->running_workers = pool->running_workers - 1;
    }
    pool->running_workers = pool->running_workers - 1;
    game::EventClose(g, done);
    return;
  }
  if (mode != 1) {
    return;
  }
  game::Stopwatch* watch = At<game::Stopwatch>(frame.Local(kStopwatch));
  game::StopwatchConstruct(g, watch);
  game::StopwatchResume(g, watch);
  AddRunningWorkers(pool, 1);
  PtrList& pending = PendingJobs(pool);
  for (;;) {
    AddRunningWorkers(pool, -1);
    const float busy = game::StopwatchSinceMark(g, watch);
    EnterLock(g, PendingLock(pool));
    g.ctx.fpscr.disableFlushMode();
    PoolLoad(pool) = float(PoolLoad(pool)) + busy;
    while (pending.size == 0) {
      LeaveLock(g, PendingLock(pool));
      u32_be* timeout = At<u32_be>(frame.Local(kWord));
      *timeout = 0xFFFFFFFFu;
      game::EventWait(g, PendingEvent(pool), timeout);  // forever
      EnterLock(g, PendingLock(pool));
    }
    PtrListNode* first = pending.head->next;
    const uint32_t job = first->value;
    EraseListNode(g, frame.Local(kEraseResult), &pending, first);
    LeaveLock(g, PendingLock(pool));
    game::StopwatchMark(g, watch);
    AddRunningWorkers(pool, 1);
    if (job == 0) {
      break;
    }
    void* object = At<void>(job);
    g.CallVirtual(object, kStartedSlot, 0u);
    if (uint8_t(g.CallVirtual(object, kIsSkippedSlot)) == 0) {
      g.CallVirtual(object, kRunSlot);
    }
    g.CallVirtual(object, kFinishedSlot);
    EnterLock(g, DoneLock(pool));
    game::PtrListInsert(g, &DoneJobs(pool), DoneJobs(pool).head, job);
    SignalEvent(g, DoneEvent(pool));
    LeaveLock(g, DoneLock(pool));
  }
  AddRunningWorkers(pool, -1);
  game::StopwatchPause(g, watch);
  watch->vtable = game::Stopwatch::kVtable;  // Stopwatch::~Stopwatch
}

// WorkerPool::OnMessage (its run-loop listener, sub_82095210): on messages 0
// and 1 it skips what's pending, posts its own job and waits for it; on 1 it
// also takes its listener off the run loop.
void PoolOnMessage(Guest& g, WorkerPool* pool, RunLoop* loop, const u32_be* message) {
  constexpr uint32_t kPostSlot = 1;
  constexpr uint32_t kSkipAllSlot = 2;
  guest::StackFrame frame(g.ctx, 128);
  if (*message != 0 && *message != 1) {
    return;
  }
  void* interface = &pool->interface_vtable;
  g.CallVirtual(interface, kSkipAllSlot);
  g.CallVirtual(interface, kPostSlot, &pool->job, 1u);
  JobWait(g, &pool->job);
  if (*message == 1) {
    g.CallVirtual(loop, RunLoop::kRemoveListenerSlot, &pool->listener_key);
  }
}

// WorkerPool's own job (sub_820952A8): sleeps a millisecond at a time until
// the pool's state word is 1.
void PoolRunJob(Guest& g, WorkerPool* pool) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* milliseconds = At<u32_be>(frame.Local(80));
  while (int32_t(uint32_t(pool->running_workers)) != 1) {
    *milliseconds = 1;
    game::ThreadSleep(g, milliseconds);
  }
}

// WorkerPool::~WorkerPool (sub_820962E0): posts its own job and waits for
// it, lists a null job per thread to end them, joins the threads, then tears
// its parts down in reverse.
void DestroyWorkerPool(Guest& g, WorkerPool* pool) {
  constexpr uint32_t kJobWord = 28;  // Post's r4 word, in this frame's argument area.
  constexpr uint32_t kTimeout = 80;
  guest::StackFrame frame(g.ctx, 176);
  pool->vtable = WorkerPool::kVtable;
  pool->second_vtable = WorkerPool::kSecondVtable;
  pool->interface_vtable = WorkerPool::kInterfaceVtable;
  PostJob(g, pool, AddressOf(&pool->job), 1, frame.Local(kJobWord));
  JobWait(g, &pool->job);

  EnterLock(g, PendingLock(pool));
  for (int32_t i = 0; i < int32_t(uint32_t(pool->thread_count)); i++) {
    game::PtrListInsert(g, &PendingJobs(pool), PendingJobs(pool).head, 0);
    SignalEvent(g, PendingEvent(pool));
  }
  LeaveLock(g, PendingLock(pool));
  for (int32_t i = 0; i < int32_t(uint32_t(pool->thread_count)); i++) {
    u32_be* timeout = At<u32_be>(frame.Local(kTimeout));
    *timeout = 0xFFFFFFFFu;
    game::ThreadJoin(g, &pool->threads[i], timeout);
  }

  pool->job_call.vtable = Delegate::kBaseVtable;
  DestroyJob(&pool->job);
  for (int i = 3; i >= 0; i--) {
    game::ThreadDestroy(&pool->threads[i]);
  }
  for (int i = 1; i >= 0; i--) {
    game::crt::EmptyFunction();  // CriticalSection::~CriticalSection
  }
  for (int i = 1; i >= 0; i--) {
    game::EventClose(g, &pool->events[i]);
  }
  for (int i = 1; i >= 0; i--) {
    PtrList& list = pool->lists[i];
    game::ListClear(g, &list);  // PtrList::Clear
    OperatorDelete(g, list.head.address);
    list.head = nullptr;
  }
  DestroyJobQueue(g, &pool->queue);
  game::EventClose(g, &pool->event);
  pool->interface_vtable = kJobBaseVtable;
  pool->second_vtable = kJobSecondBaseVtable;
  pool->vtable = game::kThreadOwnerBaseVtable;  // The base's destructor.
}

}  // namespace

// The release helpers: r3 the slot.
void game::app::DeleteAndClearSlot(Guest& g, u32_be* slot) { DeleteAndClear(g, slot); }
void game::app::DeleteGraphicsAndClearSlot(Guest& g, u32_be* slot) {
  DeleteAndClear(g, slot, kGraphicsDeleteSlot);
}

extern "C" GUEST_FUNC(sub_82090410) {
  SBX_FRAMEWORK_FALLBACK(sub_82090410)
  game::app::DeleteAndClearSlot(g, At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82090460) {
  SBX_FRAMEWORK_FALLBACK(sub_82090460)
  game::app::DeleteGraphicsAndClearSlot(g, At<u32_be>(ctx.r3.u32));
}

// PoolJob::IsSkipped (slot 6), and the second interface's thunk.
extern "C" GUEST_FUNC(sub_82090DF8) {
  SBX_FRAMEWORK_FALLBACK(sub_82090DF8)
  ctx.r3.u64 = At<PoolJob>(ctx.r3.u32)->unknown_16;
}

extern "C" GUEST_FUNC(sub_82090F08) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F08)
  ctx.r3.u64 = At<PoolJob>(ctx.r3.u32 - 4)->unknown_16;
}

// PoolJob::Posted (slot 1): r4 the owner, r5 the wait flag.
extern "C" GUEST_FUNC(sub_82090F10) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F10)
  JobPosted(At<PoolJob>(ctx.r3.u32), ctx.r4.u32, uint8_t(ctx.r5.u32));
}

// PoolJob::Started (slot 2): r4 the worker.
extern "C" GUEST_FUNC(sub_82090F28) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F28)
  JobStarted(At<PoolJob>(ctx.r3.u32), ctx.r4.u32);
}

// PoolJob::Finished (slot 3)
extern "C" GUEST_FUNC(sub_82090F38) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F38)
  At<PoolJob>(ctx.r3.u32)->state = 3;
}

// PoolJob::Skip (slot 4)
extern "C" GUEST_FUNC(sub_82090F48) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F48)
  At<PoolJob>(ctx.r3.u32)->unknown_16 = 1;
}

// PoolJob::Run (slot 5)
extern "C" GUEST_FUNC(sub_82090F58) {
  SBX_FRAMEWORK_FALLBACK(sub_82090F58)
  RunJob(g, At<PoolJob>(ctx.r3.u32));
}

// DelegateJob::Call (slot 7): the delegate's Invoke, r4 passed on.
extern "C" GUEST_FUNC(sub_8209DEB8) {
  SBX_FRAMEWORK_FALLBACK(sub_8209DEB8)
  g.CallVirtual(&At<DelegateJob>(ctx.r3.u32)->call, Delegate::kInvokeSlot, ctx.r4.u32);
}

// Job::Wait: r3 the job.
void game::app::WaitForJob(Guest& g, PoolJob* job) { JobWait(g, job); }

extern "C" GUEST_FUNC(sub_82095138) {
  SBX_FRAMEWORK_FALLBACK(sub_82095138)
  game::app::WaitForJob(g, At<PoolJob>(ctx.r3.u32));
}

// The deleting destructors (r4 the flags; return the object): the job
// interface's (slot 0 of 0x82000EB0), the pool job's without a payload (with
// its second interface's thunk, r3 at +4), DelegateJob's (likewise).
extern "C" GUEST_FUNC(sub_82095190) {
  SBX_FRAMEWORK_FALLBACK(sub_82095190)
  const uint32_t job = ctx.r3.u32;
  *At<u32_be>(job) = kJobBaseVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, job, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82090EA8) {
  SBX_FRAMEWORK_FALLBACK(sub_82090EA8)
  const uint32_t job = ctx.r3.u32;
  DestroyJob(At<PoolJob>(job));
  ctx.r3.u64 = DeleteIfFlagged(g, job, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82090EA0) {
  SBX_FRAMEWORK_FALLBACK(sub_82090EA0)
  const uint32_t job = ctx.r3.u32 - 4;
  DestroyJob(At<PoolJob>(job));
  ctx.r3.u64 = DeleteIfFlagged(g, job, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820AC998) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC998)
  const uint32_t job = ctx.r3.u32;
  DestroyDelegateJob(At<DelegateJob>(job));
  ctx.r3.u64 = DeleteIfFlagged(g, job, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820AC990) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC990)
  const uint32_t job = ctx.r3.u32 - 4;
  DestroyDelegateJob(At<DelegateJob>(job));
  ctx.r3.u64 = DeleteIfFlagged(g, job, ctx.r4.u32);
}

// JobQueue::Push (slot 1): r4 the job's address.
extern "C" GUEST_FUNC(sub_82095EB8) {
  SBX_FRAMEWORK_FALLBACK(sub_82095EB8)
  PushJob(g, At<JobQueue>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// JobQueue::Remove: r4 the job's address; returns whether it was queued.
extern "C" GUEST_FUNC(sub_82095838) {
  SBX_FRAMEWORK_FALLBACK(sub_82095838)
  ctx.r3.u64 = RemoveQueuedJob(g, At<JobQueue>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// The queue's search for Remove (std::find, with the original's loop that
// doesn't step on): r3 the result, r4 and r5 the range (list in the high
// word, node in the low), r6 the value's address.
extern "C" GUEST_FUNC(sub_820957B8) {
  SBX_FRAMEWORK_FALLBACK(sub_820957B8)
  PtrListNode* first = At<PtrListNode>(Element(ctx.r4));
  PtrListNode* last = At<PtrListNode>(Element(ctx.r5));
  const u32_be* value = At<u32_be>(ctx.r6.u32);
  if (first != last) {
    while (ReadWordAgain(value) != ReadWordAgain(&first->value)) {
    }
  }
  *At<guest::be<uint64_t>>(ctx.r3.u32) = ctx.r4.u64;
}

// PtrList::Erase(first, last): r3 the result, r4 the list, r5 and r6 the range.
extern "C" GUEST_FUNC(sub_82095910) {
  SBX_FRAMEWORK_FALLBACK(sub_82095910)
  PtrListIterator* result = At<PtrListIterator>(ctx.r3.u32);
  PtrListIterator first;
  first.list.address = uint32_t(ctx.r5.u64 >> 32);
  first.node.address = Element(ctx.r5);
  PtrListIterator last;
  last.list.address = uint32_t(ctx.r6.u64 >> 32);
  last.node.address = Element(ctx.r6);
  *result = EraseListRange(g, At<PtrList>(ctx.r4.u32), first, last);
  ctx.r3.u64 = AddressOf(result);
}

// std::for_each over a job list: r3 the result (the function), r4 and r5 the
// range, r6 the function.
extern "C" GUEST_FUNC(sub_82095C90) {
  SBX_FRAMEWORK_FALLBACK(sub_82095C90)
  const uint32_t result = ctx.r3.u32;
  const uint32_t function = ctx.r6.u32;
  ForEachJob(g, At<PtrListNode>(Element(ctx.r4)), At<PtrListNode>(Element(ctx.r5)), function);
  *At<u32_be>(result) = function;
  ctx.r3.u64 = result;
}

// The pool's skip-all predicate: r3 the job's address.
extern "C" GUEST_FUNC(sub_820951D8) {
  SBX_FRAMEWORK_FALLBACK(sub_820951D8)
  ctx.r3.u64 = SkipQueuedJob(g, At<u32_be>(ctx.r3.u32));
}

// Calls r3's virtual 4 (the job delegate's target for pool tasks; the
// skip-all's function).
extern "C" GUEST_FUNC(sub_82095798) {
  SBX_FRAMEWORK_FALLBACK(sub_82095798)
  constexpr uint32_t kSlot = 4;
  g.CallVirtual(At<void>(ctx.r3.u32), kSlot);
}

// WorkerPool's interface (r3 the pool + 8): Post (slot 1: r4 the job, r5 the
// wait flag), SkipAll (2), IsBusy (4), ResetLoad (5), LoadPerThread (6).
extern "C" GUEST_FUNC(sub_82095F10) {
  SBX_FRAMEWORK_FALLBACK(sub_82095F10)
  constexpr uint32_t kJobWord = 28;  // r4's word in the caller's argument area.
  PostJob(g, At<WorkerPool>(ctx.r3.u32 - 8), ctx.r4.u32, ctx.r5.u32, ctx.r1.u32 + kJobWord);
}

extern "C" GUEST_FUNC(sub_82095DF0) {
  SBX_FRAMEWORK_FALLBACK(sub_82095DF0)
  SkipAllJobs(g, At<WorkerPool>(ctx.r3.u32 - 8));
}

extern "C" GUEST_FUNC(sub_820956F8) {
  SBX_FRAMEWORK_FALLBACK(sub_820956F8)
  ctx.r3.u64 = PoolIsBusy(At<WorkerPool>(ctx.r3.u32 - 8));
}

extern "C" GUEST_FUNC(sub_82095718) {
  SBX_FRAMEWORK_FALLBACK(sub_82095718)
  ResetPoolLoad(g, At<WorkerPool>(ctx.r3.u32 - 8));
}

extern "C" GUEST_FUNC(sub_82095768) {
  SBX_FRAMEWORK_FALLBACK(sub_82095768)
  ctx.f1.f64 = double(PoolLoadPerThread(At<WorkerPool>(ctx.r3.u32 - 8)));
}

// WorkerPool::WaitForJob (owner slot 1, r3 the pool + 4): r4 the job.
extern "C" GUEST_FUNC(sub_82095CF0) {
  SBX_FRAMEWORK_FALLBACK(sub_82095CF0)
  constexpr uint32_t kJobWord = 28;  // r4's word in the caller's argument area.
  WaitForJob(g, At<WorkerPool>(ctx.r3.u32 - kPoolOwnerOffset), ctx.r4.u32,
             ctx.r1.u32 + kJobWord);
}

// WorkerPool::OnMessage: r3 the pool, r4 the run loop, r5 the message's address.
extern "C" GUEST_FUNC(sub_82095210) {
  SBX_FRAMEWORK_FALLBACK(sub_82095210)
  PoolOnMessage(g, At<WorkerPool>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32), At<u32_be>(ctx.r5.u32));
}

// WorkerPool's own job: r3 the pool.
extern "C" GUEST_FUNC(sub_820952A8) {
  SBX_FRAMEWORK_FALLBACK(sub_820952A8)
  PoolRunJob(g, At<WorkerPool>(ctx.r3.u32));
}

// WorkerPool::~WorkerPool, and its deleting destructor (slot 0) with the
// thunks of its +4 and +8 interfaces.
extern "C" GUEST_FUNC(sub_820962E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820962E0)
  DestroyWorkerPool(g, At<WorkerPool>(ctx.r3.u32));
}

#define SBX_FRAMEWORK_DELETE_POOL(name, adjust)                       \
  extern "C" GUEST_FUNC(name) {                                       \
    SBX_FRAMEWORK_FALLBACK(name)                                      \
    const uint32_t pool = ctx.r3.u32 - (adjust);                      \
    const uint32_t flags = ctx.r4.u32;                                \
    guest::StackFrame frame(g.ctx, 112);                              \
    DestroyWorkerPool(g, At<WorkerPool>(pool));                       \
    ctx.r3.u64 = DeleteIfFlagged(g, pool, flags);                     \
  }

SBX_FRAMEWORK_DELETE_POOL(sub_820964C8, 0)
SBX_FRAMEWORK_DELETE_POOL(sub_820957A8, 4)
SBX_FRAMEWORK_DELETE_POOL(sub_820957B0, 8)

#undef SBX_FRAMEWORK_DELETE_POOL

// --- The debug text's job ---

namespace {

// DebugText's job (sub_82090E00, its delegate's target): reads the debug font
// (DATA\DEBUG\DEBFONT.XPR) into a block of its own and hands it to the debug
// output. The file object, the open's flag byte and the size word are on its
// stack, as the file layer is handed them.
void LoadDebugFont(Guest& g, DebugText* text) {
  constexpr uint32_t kFontPath = 0x82000BC0;
  constexpr uint32_t kOpenFlag = 80;
  constexpr uint32_t kSize = 84;
  constexpr uint32_t kFile = 96;
  constexpr uint32_t kDebugOutputMode = 679;
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t file = frame.Local(kFile);
  game::GameFileConstruct(file);
  *At<uint8_t>(frame.Local(kOpenFlag)) = 0;
  if (uint8_t(game::GameFileOpenRead(g, file, kFontPath, frame.Local(kOpenFlag))) != 0) {
    const uint32_t size = game::library::WordAt12(file);  // File::Size
    text->font_size = size;
    const uint32_t block = game::memory::OperatorNewArray(g, size);  // operator new[]
    *At<u32_be>(frame.Local(kSize)) = text->font_size;
    text->font_block = block;
    game::FileRead(g, file, block, At<u32_be>(frame.Local(kSize)));  // File::ReadAll
    game::FileClose(g, file);
    DebugFontInit(g, text->font_block);
    TheDebugFont()->sort_key = kDebugOutputMode;
  }
  game::GameFileDestruct(file);  // GameFile::~GameFile
}

}  // namespace

// DebugText's job: r3 the debug text.
extern "C" GUEST_FUNC(sub_82090E00) {
  SBX_FRAMEWORK_FALLBACK(sub_82090E00)
  LoadDebugFont(g, At<DebugText>(ctx.r3.u32));
}

// --- The frame driver (the render thread's loop and its listeners) ---

namespace {

// The frame driver (400 bytes, FrameDriver::Init sub_82093280): a thread
// that draws a frame each time its frame event is signaled, and the
// listeners it calls with the frame. Its interface is at +20.
struct FrameDriver {
  static constexpr uint32_t kVtable = 0x82000D7C;
  static constexpr uint32_t kInterfaceVtable = 0x82000D6C;
  static constexpr uint32_t kInterfaceBaseVtable = 0x82000A7C;
  static constexpr uint32_t kInterfaceOffset = 20;

  game::GameThread thread;
  u32_be interface_vtable;
  u32_be interface;  // The set-up's.
  HandlerMap listeners;
  RequestVector requests;
  uint8_t unknown_56[8];
  game::DisplaySettings device;  // The video output (video_output.cpp).
  uint8_t unknown_372[12];
  u32_be frame;                // Handed to each listener.
  game::GameEvent frame_event;  // Signaled to draw a frame.
  game::GameEvent done_event;   // Signaled when it's drawn.
  uint8_t running;
  uint8_t unknown_397[3];
};
GUEST_SIZE(FrameDriver, 400);
GUEST_OFFSET(FrameDriver, listeners, 28);
GUEST_OFFSET(FrameDriver, requests, 40);
GUEST_OFFSET(FrameDriver, device, 64);
GUEST_OFFSET(FrameDriver, frame, 384);
GUEST_OFFSET(FrameDriver, running, 396);

uint32_t InterfaceOf(FrameDriver* driver) {
  return driver != nullptr ? AddressOf(driver) + FrameDriver::kInterfaceOffset : 0;
}

// FrameDriver::DeleteListener (sub_82091C98, the release's functor): the
// listener's delegate deleted.
void DeleteListener(Guest& g, uint32_t delegate) {
  guest::StackFrame frame(g.ctx, 96);
  u32_be slot = delegate;
  DeleteAndClear(g, &slot);
}

// FrameDriver::ReleaseListeners (sub_82091E80): every listener's delegate
// deleted (for_each with DeleteListener), then the map cleared.
void ReleaseListeners(Guest& g, FrameDriver* driver) {
  guest::StackFrame frame(g.ctx, 128);
  HandlerMap* map = &driver->listeners;
  {
    guest::StackFrame for_each(g.ctx, 112);
    HandlerMapIterator it;
    it.map = map;
    it.node = map->head->left;
    HandlerNode* last = map->head;
    while (it.node.get() != last) {
      DeleteListener(g, it.node->delegate.address);
      Increment(it);
    }
  }
  ClearMap(g, map);
}

// FrameDriver::OnEvent (its run-loop listener, sub_82091F18): on event 1
// (quit) its listeners go, then its tick handlers (2, 16) and its listener
// (6) come off the run loop.
void FrameDriverOnEvent(Guest& g, FrameDriver* driver, RunLoop* loop, const u32_be* event) {
  guest::StackFrame frame(g.ctx, 112);
  if (*event != 1) {
    return;
  }
  ReleaseListeners(g, driver);
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = 2;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, key);
  *key = 16;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, key);
  *key = 6;
  g.CallVirtual(loop, RunLoop::kRemoveListenerSlot, key);
}

// The render thread's loop (FrameDriver slot 1, sub_82092050): waits for the
// frame event, draws the frame, signals it done, while running.
void FrameDriverLoop(Guest& g, FrameDriver* driver) {
  guest::StackFrame frame(g.ctx, 128);
#ifdef SBX_RENDERER
  renderer::Renderer_SetBetweenTicksLoop(true);
#endif
  while (driver->running != 0) {
    u32_be* timeout = At<u32_be>(frame.Local(80));
    bool signaled = false;
#ifdef SBX_RENDERER
    // Tick replay: frames between ticks while the next list is awaited, each
    // at its frame slot; the list goes first when it comes.
    std::chrono::steady_clock::time_point at;
    while (driver->running != 0 && renderer::Renderer_NextBetweenTicks(at)) {
      const auto until = at - std::chrono::milliseconds(1);
      const auto now = std::chrono::steady_clock::now();
      *timeout = until > now ? uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            until - now)
                                            .count())
                             : 0u;
      if (game::EventWait(g, &driver->frame_event, timeout)) {
        signaled = true;
        break;
      }
      subtick::FramePacer::SleepUntil(at);
      *timeout = 0;
      if (game::EventWait(g, &driver->frame_event, timeout)) {
        signaled = true;
        break;
      }
      renderer::Renderer_DrawBetweenTicks();
    }
#endif
    if (!signaled) {
      *timeout = 0xFFFFFFFFu;
      game::EventWait(g, &driver->frame_event, timeout);  // forever
    }
    subtick::DrawFrame(g, AddressOf(driver));  // Renderer::DrawFrame (subtick wraps it)
    game::EventSignal(g, &driver->done_event);
  }
#ifdef SBX_RENDERER
  renderer::Renderer_SetBetweenTicksLoop(false);
#endif
}

// FrameDriver::ApplyRequest (the requests' functor, sub_82092D78): type 0
// adds a listener, 1 removes one (its delegate deleted).
void ApplyFrameDriverRequest(Guest& g, FrameDriver* driver, uint32_t type, uint32_t key,
                             uint32_t delegate) {
  if (type == 0) {
    guest::StackFrame frame(g.ctx, 128);
    game::app::HandlerMapInsert(g, &driver->listeners, key, delegate);
  } else if (type == 1) {
    HandlerMapRemove(g, &driver->listeners, key);
  }
}

// FrameDriver::CallListener (the draw's functor, sub_82091B98): the
// listener's delegate invoked with the interface and the frame.
void CallFrameListener(Guest& g, FrameDriver* driver, uint32_t delegate) {
  guest::StackFrame frame(g.ctx, 96);
  g.CallVirtual(At<void>(delegate), Delegate::kInvokeSlot, InterfaceOf(driver),
                uint32_t(driver->frame));
}

// Renderer::DrawFrame (sub_82091FB0, the render thread): locks the device,
// keeps it as the frame, hands the frame to each listener in key order, and
// unlocks the device.
void DrawFrame(Guest& g, FrameDriver* driver) {
  guest::StackFrame frame(g.ctx, 144);
  driver->frame = game::VideoOutputLockDevice(g, &driver->device);
  {
    guest::StackFrame for_each(g.ctx, 112);  // HandlerMap::ForEach
    HandlerMapIterator it;
    it.map = &driver->listeners;
    it.node = driver->listeners.head->left;
    HandlerNode* last = driver->listeners.head;
    while (it.node.get() != last) {
      CallFrameListener(g, driver, it.node->delegate.address);
      Increment(it);
    }
  }
  game::VideoOutputUnlockDevice(g, &driver->device, &driver->frame);
}

// Renderer::WaitForFrame (sub_82092E60, the main thread): waits for the
// frame being drawn, then applies the listener requests queued meanwhile and
// clears them.
void WaitForFrame(Guest& g, FrameDriver* driver) {
  guest::StackFrame frame(g.ctx, 144);
  u32_be* timeout = At<u32_be>(frame.Local(80));
  *timeout = 0xFFFFFFFFu;
  game::EventWait(g, &driver->done_event, timeout);  // forever
  {
    guest::StackFrame for_each(g.ctx, 128);  // App::ForEachRequest
    const uint32_t last = driver->requests.last.address;
    for (uint32_t at = driver->requests.first.address; at != last; at += sizeof(Request)) {
      const Request* request = At<Request>(at);
      ApplyFrameDriverRequest(g, driver, request->type, request->key,
                              request->delegate.address);
    }
  }
  game::app::RequestsClear(&driver->requests);
}

// FrameDriver::AddListener (interface slot 1, sub_820931E0): queued as
// request 0 with a clone of the delegate.
void FrameDriverAddListener(Guest& g, FrameDriver* driver, const u32_be* key,
                            Delegate* delegate) {
  guest::StackFrame frame(g.ctx, 112);
  Request request;
  request.type = 0;
  request.key = *key;
  request.delegate.address = g.CallVirtual(delegate, Delegate::kCloneSlot);
  game::app::RequestsPushBack(g, &driver->requests, request);
}

// FrameDriver::RemoveListener (interface slot 2, sub_82093240): queued as
// request 1. The request's delegate word is the original's stack word, never
// written.
void FrameDriverRemoveListener(Guest& g, FrameDriver* driver, const u32_be* key) {
  guest::StackFrame frame(g.ctx, 112);
  Request* request = At<Request>(frame.Local(80));
  request->key = *key;
  request->type = 1;
  game::app::RequestsPushBack(g, &driver->requests, *request);
}

// FrameDriver::Init's frame: the key, the thread's processor and priority
// words, and the delegates it hands on.
struct FrameDriverFrame {
  uint8_t linkage[80];
  u32_be key;  // Then the thread's priority.
  uint8_t unknown_84[4];
  u32_be processor;  // The thread's processor (first the member pointer's copy).
  uint8_t unknown_92[4];
  MemberDelegate on_start_frame;
  MemberDelegate on_wait;
  MemberDelegate on_event;
  MemberDelegate on_frame;
  MemberDelegate on_present;
  uint8_t unknown_176[80];
};
GUEST_SIZE(FrameDriverFrame, 256);
GUEST_OFFSET(FrameDriverFrame, processor, 88);
GUEST_OFFSET(FrameDriverFrame, on_start_frame, 96);
GUEST_OFFSET(FrameDriverFrame, on_present, 160);

// FrameDriver::Init (sub_82093280): the thread, listener map and request
// list, the video output (display mode 2) and the two events; then its start
// frame (tick handler 2), wait for frame (tick handler 16) and event
// listener (6) on the run loop, its own frame listeners 3 (the front buffer
// resolve) and 5 (present), and the render thread started on processor 1
// at priority 2. The device the display set-up returns is let go by this
// thread.
uint32_t ConstructFrameDriver(Guest& g, uint32_t address, const ServiceSetUp* set_up) {
  constexpr uint32_t kStartFrame = 0x82091B58;
  constexpr uint32_t kWaitForFrame = 0x82092E60;
  constexpr uint32_t kOnEvent = 0x82091F18;
  constexpr uint32_t kResolveFrontBuffer = 0x82091CC0;
  constexpr uint32_t kPresent = 0x82091B60;
  constexpr uint32_t kDisplayMode = 2;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(FrameDriverFrame)));
  FrameDriverFrame* frame = At<FrameDriverFrame>(stack.Local(0));
  FrameDriver* driver = At<FrameDriver>(address);
  game::ThreadConstruct(&driver->thread);
  driver->interface_vtable = FrameDriver::kInterfaceBaseVtable;
  *At<u32_be>(address) = FrameDriver::kVtable;
  driver->interface_vtable = FrameDriver::kInterfaceVtable;
  ConstructMap(g, &driver->listeners);
  driver->requests.first.address = 0;
  driver->requests.last.address = 0;
  driver->requests.end.address = 0;
  game::VideoOutputConstruct(g, &driver->device);
  game::EventCreate(g, &driver->frame_event);
  game::EventCreate(g, &driver->done_event);
  driver->interface = set_up->interface;
  driver->running = 1;
  const uint32_t device = game::VideoOutputSetUpDisplay(g, &driver->device, kDisplayMode);
  renderer::device::link::ReleaseThreadOwnership(device);  // ReleaseThreadOwnership

  // Each delegate's member pointer goes through the frame's processor word
  // and the one after it, as the original copies it.
  auto member = [&](MemberDelegate* delegate, uint32_t function) {
    frame->processor = function;
    *At<u32_be>(AddressOf(&frame->processor) + 4) = 0;
    *delegate = {MemberDelegate::kVtable, address, function, 0};
  };
  RunLoop* run_loop = set_up->run_loop;
  member(&frame->on_start_frame, kStartFrame);
  frame->key = 2;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_start_frame);
  member(&frame->on_wait, kWaitForFrame);
  frame->on_start_frame.vtable = MemberDelegate::kBaseVtable;  // Its destructor.
  frame->key = 16;
  g.CallVirtual(run_loop, RunLoop::kAddTickHandlerSlot, &frame->key, &frame->on_wait);
  member(&frame->on_event, kOnEvent);
  frame->on_wait.vtable = MemberDelegate::kBaseVtable;
  frame->key = 6;
  g.CallVirtual(run_loop, RunLoop::kAddListenerSlot, &frame->key, &frame->on_event);
  member(&frame->on_frame, kResolveFrontBuffer);
  frame->on_event.vtable = MemberDelegate::kBaseVtable;
  frame->key = 3;
  FrameDriverAddListener(g, driver, &frame->key, At<Delegate>(AddressOf(&frame->on_frame)));
  member(&frame->on_present, kPresent);
  frame->on_frame.vtable = MemberDelegate::kBaseVtable;
  frame->key = 5;
  FrameDriverAddListener(g, driver, &frame->key, At<Delegate>(AddressOf(&frame->on_present)));
  frame->on_present.vtable = MemberDelegate::kBaseVtable;
  frame->key = 2;       // The priority.
  frame->processor = 1;
  game::ThreadBegin(g, &driver->thread, address, &frame->processor, &frame->key);
  return address;
}

// FrameDriver::~FrameDriver (sub_82093010): stops the thread (running off,
// the frame event signaled, joined), then its parts torn down.
void DestroyFrameDriver(Guest& g, FrameDriver* driver) {
  guest::StackFrame frame(g.ctx, 128);
  driver->interface_vtable = FrameDriver::kInterfaceVtable;
  *At<u32_be>(AddressOf(driver)) = FrameDriver::kVtable;
  driver->running = 0;
  game::EventSignal(g, &driver->frame_event);
  u32_be* timeout = At<u32_be>(frame.Local(80));
  *timeout = 0xFFFFFFFFu;
  game::ThreadJoin(g, &driver->thread, timeout);
  game::VideoOutputRelease(g, &driver->device);
  game::EventClose(g, &driver->done_event);
  game::EventClose(g, &driver->frame_event);
  game::VideoOutputDestroy(g, &driver->device);
  if (driver->requests.first.address != 0) {
    OperatorDelete(g, driver->requests.first.address);
  }
  driver->requests.first.address = 0;
  driver->requests.last.address = 0;
  driver->requests.end.address = 0;
  game::app::HandlerMapDestroy(g, &driver->listeners);
  driver->interface_vtable = FrameDriver::kInterfaceBaseVtable;
  game::ThreadDestroy(&driver->thread);
}

}  // namespace

// A word's address 44 bytes into the object (identical code in several
// vtables: the frame driver interface's slot 3 (its device), and two at
// 0x8204AF64 and 0x8204AFB4).
extern "C" GUEST_FUNC(sub_82091B50) {
  SBX_FRAMEWORK_FALLBACK(sub_82091B50)
  ctx.r3.u64 = ctx.r3.u32 + 44;
}

// FrameDriver::StartFrame: its frame event signaled. Tick replay then waits
// for the next tick (subtick/frame_pacer.h).
extern "C" GUEST_FUNC(sub_82091B58) {
  SBX_FRAMEWORK_FALLBACK(sub_82091B58)
  game::EventSignal(g, &At<FrameDriver>(ctx.r3.u32)->frame_event);
  subtick::FramePacer_AfterFrameKick();
}

// FrameDriver::Present: the device wrapper's two calls.
extern "C" GUEST_FUNC(sub_82091B60) {
  SBX_FRAMEWORK_FALLBACK(sub_82091B60)
  FrameDriver* driver = At<FrameDriver>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 96);
  game::VideoOutputPresent(g, &driver->device);
  game::VideoOutputUnbindAll(g, &driver->device);
}

// FrameDriver::CallListener (the draw's functor): r4 the key and the
// listener's delegate; Invoke with the interface and the frame.
extern "C" GUEST_FUNC(sub_82091B98) {
  SBX_FRAMEWORK_FALLBACK(sub_82091B98)
  CallFrameListener(g, At<FrameDriver>(ctx.r3.u32), Element(ctx.r4));
}

// Renderer::DrawFrame and Renderer::WaitForFrame. Called from subtick's
// wrappers (src/subtick/renderer_hooks.cpp).
void game::app::RendererDrawFrame(Guest& g, uint32_t driver) {
  DrawFrame(g, At<FrameDriver>(driver));
}

void game::app::RendererWaitForFrame(Guest& g, uint32_t driver) {
  WaitForFrame(g, At<FrameDriver>(driver));
}

// The release's functor: r4 the key and the listener's delegate.
extern "C" GUEST_FUNC(sub_82091C98) {
  SBX_FRAMEWORK_FALLBACK(sub_82091C98)
  DeleteListener(g, Element(ctx.r4));
}

// A frame driver tick handler: the device wrapper's begin, then the engine's
// call with r5.
extern "C" GUEST_FUNC(sub_82091CC0) {
  SBX_FRAMEWORK_FALLBACK(sub_82091CC0)
  FrameDriver* driver = At<FrameDriver>(ctx.r3.u32);
  const uint32_t argument = ctx.r5.u32;
  guest::StackFrame frame(g.ctx, 96);
  renderer::ResolveFrontBuffer(g, guest::AddressOf(&driver->device));  // VideoOutput::ResolveFrontBuffer (wrapped)
  renderer::device::link::FinishCommands(g, argument);
}

extern "C" GUEST_FUNC(sub_82091E80) {
  SBX_FRAMEWORK_FALLBACK(sub_82091E80)
  ReleaseListeners(g, At<FrameDriver>(ctx.r3.u32));
}

// FrameDriver::OnEvent: r4 the run loop, r5 the event's address.
extern "C" GUEST_FUNC(sub_82091F18) {
  SBX_FRAMEWORK_FALLBACK(sub_82091F18)
  FrameDriverOnEvent(g, At<FrameDriver>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32),
                     At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82092050) {
  SBX_FRAMEWORK_FALLBACK(sub_82092050)
  FrameDriverLoop(g, At<FrameDriver>(ctx.r3.u32));
}

// FrameDriver::ApplyRequest: r4 the type and key, r5's high word the delegate.
extern "C" GUEST_FUNC(sub_82092D78) {
  SBX_FRAMEWORK_FALLBACK(sub_82092D78)
  ApplyFrameDriverRequest(g, At<FrameDriver>(ctx.r3.u32), uint32_t(ctx.r4.u64 >> 32),
                          Element(ctx.r4), uint32_t(ctx.r5.u64 >> 32));
}

// FrameDriver::~FrameDriver, its deleting destructor (slot 0) and the
// interface's thunk (r3 at +20).
extern "C" GUEST_FUNC(sub_82093010) {
  SBX_FRAMEWORK_FALLBACK(sub_82093010)
  DestroyFrameDriver(g, At<FrameDriver>(ctx.r3.u32));
}

#define SBX_FRAMEWORK_DELETE_DRIVER(name, adjust)                \
  extern "C" GUEST_FUNC(name) {                                  \
    SBX_FRAMEWORK_FALLBACK(name)                                 \
    const uint32_t driver = ctx.r3.u32 - (adjust);               \
    const uint32_t flags = ctx.r4.u32;                           \
    guest::StackFrame frame(g.ctx, 112);                         \
    DestroyFrameDriver(g, At<FrameDriver>(driver));              \
    ctx.r3.u64 = DeleteIfFlagged(g, driver, flags);              \
  }

SBX_FRAMEWORK_DELETE_DRIVER(sub_82093190, 0)
SBX_FRAMEWORK_DELETE_DRIVER(sub_820930C8, FrameDriver::kInterfaceOffset)

#undef SBX_FRAMEWORK_DELETE_DRIVER

// FrameDriver's interface (r3 at +20): AddListener (r4 the key's address, r5
// the delegate) and RemoveListener (r4 the key's address).
extern "C" GUEST_FUNC(sub_820931E0) {
  SBX_FRAMEWORK_FALLBACK(sub_820931E0)
  FrameDriverAddListener(g, At<FrameDriver>(ctx.r3.u32 - FrameDriver::kInterfaceOffset),
                         At<u32_be>(ctx.r4.u32), At<Delegate>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82093240) {
  SBX_FRAMEWORK_FALLBACK(sub_82093240)
  FrameDriverRemoveListener(g, At<FrameDriver>(ctx.r3.u32 - FrameDriver::kInterfaceOffset),
                            At<u32_be>(ctx.r4.u32));
}

// The handler maps' lower bound (r3 the map, r4 the key's address), find (r3
// the result, r4 the map, r5 the key's address), erase (r3 the result, r4 the
// map, r5 the iterator) and erase of a subtree (r3 the map, r4 the node).
extern "C" GUEST_FUNC(sub_82091CF8) {
  SBX_FRAMEWORK_FALLBACK(sub_82091CF8)
  ctx.r3.u64 = AddressOf(LowerBoundNode(At<HandlerMap>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32)));
}

extern "C" GUEST_FUNC(sub_820920B0) {
  SBX_FRAMEWORK_FALLBACK(sub_820920B0)
  HandlerMapIterator* result = At<HandlerMapIterator>(ctx.r3.u32);
  *result = FindInMap(g, At<HandlerMap>(ctx.r4.u32), *At<u32_be>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(result);
}

extern "C" GUEST_FUNC(sub_82092148) {
  SBX_FRAMEWORK_FALLBACK(sub_82092148)
  HandlerMapIterator* result = At<HandlerMapIterator>(ctx.r3.u32);
  HandlerMapIterator where;
  where.map.address = uint32_t(ctx.r5.u64 >> 32);
  where.node.address = Element(ctx.r5);
  *result = EraseInMap(g, At<HandlerMap>(ctx.r4.u32), where);
  ctx.r3.u64 = AddressOf(result);
}

extern "C" GUEST_FUNC(sub_8209A2D0) {
  SBX_FRAMEWORK_FALLBACK(sub_8209A2D0)
  EraseSubtree(g, At<HandlerMap>(ctx.r3.u32), At<HandlerNode>(ctx.r4.u32));
}

// --- The graphics service's virtuals and the render service's listener ---

namespace {

// GraphicsService's virtuals (vtable 0x82000F18).
struct GraphicsServiceSlots {
  static constexpr uint32_t kFlipWorkMemory = 2;
  static constexpr uint32_t kOnEvent = 3;
};

// GraphicsService::Boot (slot 0, sub_820967A0): with the display's device
// held, the game's boot-time graphics set-up (82137710) on it.
void BootGraphicsService(Guest& g, GraphicsService* service) {
  constexpr uint32_t kGetRendererSlot = 2;
  constexpr uint32_t kGetDisplaySlot = 3;
  constexpr uint32_t kDevice = 80;
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t renderer = g.CallVirtual(At<void>(service->interface), kGetRendererSlot);
  const uint32_t display = g.CallVirtual(At<void>(renderer), kGetDisplaySlot);
  const uint32_t device = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(display));  // Holds the device.
  *At<u32_be>(frame.Local(kDevice)) = device;
  game::PostEffectsInitBoot(g, device);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(display), At<guest::u32_be>(frame.Local(kDevice)));  // Lets the device go.
}

// GraphicsService::OnEvent (slot 3, sub_82096708): on event 1 (quit) its
// tick handlers 3 and 20 and listener 8 come off the run loop.
void GraphicsServiceOnEvent(Guest& g, RunLoop* loop, const u32_be* event) {
  guest::StackFrame frame(g.ctx, 112);
  if (*event != 1) {
    return;
  }
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = 3;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, key);
  *key = 20;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, key);
  *key = 8;
  g.CallVirtual(loop, RunLoop::kRemoveListenerSlot, key);
}

// GraphicsService::RecordConstants (slot 5, sub_82096848): four records on
// the command list: two shader constant set-ups (7, 1, 0x15601 and
// 0x1014C01), each followed by its 16-byte value kept in data.
void RecordGraphicsConstants(Guest& g, uint32_t commands) {
  constexpr uint32_t kSetConstants = 7;
  constexpr uint32_t kFirstRegister = 0x00015601;
  constexpr uint32_t kSecondRegister = 0x01014C01;
  constexpr uint32_t kFirstValue = 0x8264EA80;
  constexpr uint32_t kSecondValue = 0x8264EA90;
  guest::StackFrame frame(g.ctx, 112);
  struct ConstantRecord {
    u32_be command;
    u32_be count;
    u32_be target;
  };
  const uint32_t values[2] = {kFirstValue, kSecondValue};
  const uint32_t targets[2] = {kFirstRegister, kSecondRegister};
  for (int i = 0; i < 2; i++) {
    ConstantRecord* record = At<ConstantRecord>(game::CommandListTake(g, At<game::CommandList>(commands), 1u));  // Reserve
    if (i == 0) {
      record->target = targets[i];
      record->command = kSetConstants;
      record->count = 1;
    } else {
      record->command = kSetConstants;
      record->count = 1;
      record->target = targets[i];
    }
    uint8_t* value = At<uint8_t>(game::CommandListTake(g, At<game::CommandList>(commands), 1u));
    std::memcpy(value, At<uint8_t>(values[i]), 16);
  }
}

// GraphicsService::RecordSamplers (sub_82096518, probably the samplers'
// states): 24 records of three words on the command list, then one with only
// its first two words set (the third left as the slot held it).
void RecordGraphicsSamplers(Guest& g, uint32_t commands) {
  guest::StackFrame frame(g.ctx, 144);
  struct Record {
    u32_be words[3];
  };
  auto record = [&](uint32_t a, uint32_t b, uint32_t c) {
    Record* r = At<Record>(game::CommandListTake(g, At<game::CommandList>(commands), 1u));  // Reserve
    r->words[1] = b;
    r->words[0] = a;
    r->words[2] = c;
  };
  record(2, 8, 0);
  for (uint32_t i = 0; i < 4; i++) {
    record(i, 0, 2);
    record(i, 4, 2);
  }
  record(2, 12, 0);
  for (uint32_t i = 0; i < 4; i++) {
    record(i, 20, 0);
    record(i, 16, 0);
    record(i, 24, 2);
  }
  record(1, 1, 0);
  Record* last = At<Record>(game::CommandListTake(g, At<game::CommandList>(commands), 1u));
  last->words[1] = 0;
  last->words[0] = 328;
}

// GraphicsService::RecordDefaultStates (slot 1, sub_82096900, once at boot):
// the default state chunks the frame's passes start from, recorded on the
// scene's command list and handed to its render queue. The steps and the
// queue keys are tables (written from the original by
// tools/native_gen/gen_state_chunks.py): each step takes one command list
// slot (or does one call) in the original's order. A chunk is a header slot
// (kind 5) and its commands, each a [command, item count, 0] slot and its
// items, the last command 36. Sampler state 28's value is the float kept at
// 0x8296DD54, read when its slot is written.
struct StateStep {
  enum Kind : uint8_t {
    kOpenChunk,
    kCloseChunk,
    kChunk,              // A chunk's header slot (kept for the submits).
    kWords,              // A slot with its first `count` words set.
    kBlock,              // The clear's item (ClearItem).
    kSamplerBias,        // [sampler, 28, the bias].
    kVertexShader,       // The shared vertex shader (pair 0).
    kPixelShader,        // The shared pixel shader (pair 0).
    kRecordConstants,    // The service's own slot 5.
    kRecordSamplers,     // The service's own slot 6.
  };
  Kind kind;
  uint8_t count;
  uint32_t words[4];
};

constexpr StateStep OpenChunk() { return {StateStep::kOpenChunk, 0, {}}; }
constexpr StateStep CloseChunk() { return {StateStep::kCloseChunk, 0, {}}; }
constexpr StateStep Chunk() { return {StateStep::kChunk, 0, {}}; }
constexpr StateStep Empty() { return {StateStep::kWords, 0, {}}; }
template <typename... Values>
constexpr StateStep Words(Values... values) {
  return {StateStep::kWords, uint8_t(sizeof...(Values)), {uint32_t(values)...}};
}
constexpr StateStep Block() { return {StateStep::kBlock, 0, {}}; }
constexpr StateStep SamplerBias(uint32_t sampler) { return {StateStep::kSamplerBias, 0, {sampler}}; }
constexpr StateStep SharedVertexShader() { return {StateStep::kVertexShader, 0, {}}; }
constexpr StateStep SharedPixelShader() { return {StateStep::kPixelShader, 0, {}}; }
constexpr StateStep RecordConstants() { return {StateStep::kRecordConstants, 0, {}}; }
constexpr StateStep RecordSamplers() { return {StateStep::kRecordSamplers, 0, {}}; }

struct ChunkSubmit {
  uint32_t chunk;
  uint32_t key;
};

constexpr StateStep kDefaultStateSteps[] = {
    OpenChunk(),
    Chunk(),  // chunk 0
    Words(29, 1, 0),  // targets put back, 1 items
    Words(143),
    Words(26, 1, 0),  // clear, 1 items
    Block(),  // 280 bytes: +0=0x0, +4=0x0, +8=0x31, +268=0xff000000, +272=0x0, +276=0x0
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 1
    Words(1, 12, 0),  // render states, 12 items
    Words(60, 0),
    Words(96, 0),
    Words(100, 0),
    Words(104, 4),
    Words(40, 1),
    Words(48, 1),
    Words(52, 0),
    Words(44, 6),
    Words(312, 0),
    Words(316, 0),
    Words(320, 0),
    Words(324, 0),
    Words(2, 21, 0),  // sampler states, 21 items
    SamplerBias(0),
    Words(0, 20, 1),
    Words(0, 16, 1),
    Words(0, 24, 1),
    SamplerBias(1),
    Words(1, 20, 1),
    Words(1, 16, 1),
    Words(1, 24, 1),
    SamplerBias(2),
    Words(2, 20, 1),
    Words(2, 16, 1),
    Words(2, 24, 1),
    SamplerBias(3),
    Words(3, 20, 1),
    Words(3, 16, 1),
    Words(3, 24, 1),
    Words(6, 20, 1),
    Words(6, 16, 1),
    Words(6, 24, 2),
    Words(6, 0, 2),
    Words(6, 4, 2),
    RecordConstants(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 2
    Words(1, 12, 0),  // render states, 12 items
    Words(60, 1),
    Words(96, 1),
    Words(100, 0),
    Words(104, 4),
    Words(40, 1),
    Words(48, 1),
    Words(52, 0),
    Words(44, 6),
    Words(312, 1),
    Words(316, 1),
    Words(320, 1),
    Words(324, 1),
    RecordConstants(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 3
    Words(34, 1, 0),  // targets saved, 1 items
    Empty(),
    Words(23, 4, 0),  // render targets, 4 items
    Words(0, 0),
    Words(1, 0),
    Words(2, 0),
    Words(3, 0),
    Words(8, 1, 0),  // vertex shader, 1 items
    SharedVertexShader(),
    Words(9, 1, 0),  // pixel shader, 1 items
    Words(0),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 4
    Words(35, 1, 0),  // targets restored, 1 items
    Empty(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 5
    Words(1, 10, 0),  // render states, 10 items
    Words(60, 1),
    Words(96, 0),
    Words(40, 0),
    Words(48, 0),
    Words(52, 0),
    Words(44, 6),
    Words(312, 1),
    Words(316, 1),
    Words(320, 1),
    Words(324, 1),
    Words(2, 14, 0),  // sampler states, 14 items
    Words(0, 20, 0),
    Words(0, 16, 0),
    Words(0, 24, 2),
    Words(1, 20, 0),
    Words(1, 16, 0),
    Words(1, 24, 2),
    Words(2, 20, 0),
    Words(2, 16, 0),
    Words(2, 24, 2),
    Words(3, 20, 0),
    Words(3, 16, 0),
    Words(3, 24, 2),
    Words(6, 0, 2),
    Words(6, 4, 2),
    RecordSamplers(),
    Words(30, 1, 0),  // viewport, 1 items
    Words(0, 0x50002d0, 0, 0x3f800000),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 6
    Words(1, 10, 0),  // render states, 10 items
    Words(60, 1),
    Words(96, 0),
    Words(40, 0),
    Words(48, 0),
    Words(52, 0),
    Words(44, 6),
    Words(312, 1),
    Words(316, 1),
    Words(320, 1),
    Words(324, 1),
    Words(2, 14, 0),  // sampler states, 14 items
    Words(0, 20, 0),
    Words(0, 16, 0),
    Words(0, 24, 2),
    Words(1, 20, 0),
    Words(1, 16, 0),
    Words(1, 24, 2),
    Words(2, 20, 0),
    Words(2, 16, 0),
    Words(2, 24, 2),
    Words(3, 20, 0),
    Words(3, 16, 0),
    Words(3, 24, 2),
    Words(6, 0, 2),
    Words(6, 4, 2),
    RecordSamplers(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 7
    Words(34, 1, 0),  // targets saved, 1 items
    Empty(),
    Words(23, 4, 0),  // render targets, 4 items
    Words(0, 0),
    Words(1, 0),
    Words(2, 0),
    Words(3, 0),
    Words(8, 1, 0),  // vertex shader, 1 items
    SharedVertexShader(),
    Words(9, 2, 0),  // pixel shader, 2 items
    SharedPixelShader(),
    Words(0),
    Words(1, 10, 0),  // render states, 10 items
    Words(60, 1),
    Words(96, 1),
    Words(100, 0),
    Words(104, 6),
    Words(40, 1),
    Words(48, 1),
    Words(52, 0),
    Words(44, 6),
    Words(208, 0xb8d1b717),
    Words(204, 0xc1000000),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 8
    Words(1, 2, 0),  // render states, 2 items
    Words(208, 0),
    Words(204, 0),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 9
    Words(35, 1, 0),  // targets restored, 1 items
    Empty(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 10
    Words(8, 1, 0),  // vertex shader, 1 items
    SharedVertexShader(),
    Words(9, 1, 0),  // pixel shader, 1 items
    SharedPixelShader(),
    Words(1, 9, 0),  // render states, 9 items
    Words(60, 0),
    Words(96, 1),
    Words(100, 0),
    Words(104, 6),
    Words(40, 0),
    Words(48, 1),
    Words(52, 0),
    Words(44, 6),
    Words(212, 1),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 11
    Words(1, 1, 0),  // render states, 1 items
    Words(212, 2),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 12
    Words(1, 1, 0),  // render states, 1 items
    Words(212, 4),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 13
    Words(1, 1, 0),  // render states, 1 items
    Words(212, 8),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 14
    Words(1, 2, 0),  // render states, 2 items
    Words(212, 15),
    Words(40, 1),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 15
    Words(1, 1, 0),  // render states, 1 items
    Words(40, 0),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 16
    Words(1, 12, 0),  // render states, 12 items
    Words(60, 0),
    Words(96, 0),
    Words(100, 0),
    Words(104, 6),
    Words(40, 0),
    Words(48, 0),
    Words(52, 0),
    Words(44, 6),
    Words(312, 0),
    Words(316, 0),
    Words(320, 0),
    Words(324, 0),
    Words(2, 21, 0),  // sampler states, 21 items
    SamplerBias(0),
    Words(0, 20, 1),
    Words(0, 16, 1),
    Words(0, 24, 1),
    SamplerBias(1),
    Words(1, 20, 1),
    Words(1, 16, 1),
    Words(1, 24, 1),
    SamplerBias(2),
    Words(2, 20, 1),
    Words(2, 16, 1),
    Words(2, 24, 1),
    SamplerBias(3),
    Words(3, 20, 1),
    Words(3, 16, 1),
    Words(3, 24, 1),
    Words(6, 20, 1),
    Words(6, 16, 1),
    Words(6, 24, 2),
    Words(6, 0, 2),
    Words(6, 4, 2),
    RecordConstants(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    Chunk(),  // chunk 17
    Words(1, 12, 0),  // render states, 12 items
    Words(60, 0),
    Words(96, 0),
    Words(100, 0),
    Words(104, 6),
    Words(40, 0),
    Words(48, 0),
    Words(52, 0),
    Words(44, 6),
    Words(312, 0),
    Words(316, 0),
    Words(320, 0),
    Words(324, 0),
    Words(2, 21, 0),  // sampler states, 21 items
    SamplerBias(0),
    Words(0, 20, 1),
    Words(0, 16, 1),
    Words(0, 24, 1),
    SamplerBias(1),
    Words(1, 20, 1),
    Words(1, 16, 1),
    Words(1, 24, 1),
    SamplerBias(2),
    Words(2, 20, 1),
    Words(2, 16, 1),
    Words(2, 24, 1),
    SamplerBias(3),
    Words(3, 20, 1),
    Words(3, 16, 1),
    Words(3, 24, 1),
    Words(6, 20, 1),
    Words(6, 16, 1),
    Words(6, 24, 2),
    Words(6, 0, 2),
    Words(6, 4, 2),
    RecordConstants(),
    Words(36, 0, 0),  // command 36 (the chunk's end)
    CloseChunk(),
};
constexpr ChunkSubmit kDefaultStateSubmits[] = {  // {chunk, key}
    {16, 157},
    {3, 162},
    {4, 162},
    {1, 50},
    {1, 56},
    {1, 62},
    {1, 68},
    {1, 74},
    {1, 80},
    {1, 86},
    {1, 92},
    {1, 98},
    {17, 103},
    {1, 161},
    {1, 167},
    {1, 151},
    {2, 153},
    {6, 155},
    {2, 52},
    {2, 58},
    {2, 64},
    {2, 70},
    {2, 76},
    {2, 82},
    {2, 88},
    {2, 94},
    {2, 100},
    {2, 269},
    {5, 597},
    {5, 123},
    {5, 601},
    {7, 16},
    {8, 20},
    {9, 21},
    {10, 4},
    {11, 6},
    {12, 8},
    {13, 10},
    {14, 12},
    {15, 13},
    {7, 41},
    {8, 45},
    {9, 46},
    {10, 29},
    {11, 31},
    {12, 33},
    {13, 35},
    {14, 37},
    {15, 38},
    {16, 378},
    {3, 383},
    {4, 385},
    {1, 382},
    {1, 388},
    {1, 372},
    {2, 374},
    {6, 376},
    {2, 490},
};

constexpr uint32_t kDefaultStateChunks = 18;

// The service's own virtuals the steps call (GraphicsService's vtable).
struct GraphicsServiceRecordSlots {
  static constexpr uint32_t kRecordConstants = 5;  // sub_82096848
  static constexpr uint32_t kRecordSamplers = 6;   // sub_82096518
};

void RecordDefaultStates(Guest& g, GraphicsService* service) {
  constexpr uint32_t kGetSceneSlot = 3;  // The interface's render service.
  constexpr uint32_t kGroup0Key = 0x8296DD6C;
  constexpr uint32_t kGroup1Key = 0x8296DD60;
  constexpr uint32_t kDepthPassKey = 0x8296DD68;
  constexpr uint32_t kSamplerBiasValue = 0x8296DD54;  // A float.
  constexpr uint32_t kSceneTarget = 0x8265CD6C;       // Holds the scene target.
  constexpr uint32_t kChunkHeaderKind = 5;
  guest::StackFrame frame(g.ctx, 320);
  void* scene = At<void>(g.CallVirtual(At<void>(service->interface), kGetSceneSlot));
  game::CommandList* list =
      At<game::CommandList>(g.CallVirtual(scene, game::RenderSceneSlots::kCommandList));
  void* queue = At<void>(g.CallVirtual(scene, game::RenderSceneSlots::kRenderQueue));
  *At<u32_be>(kGroup0Key) = 168;
  *At<u32_be>(kGroup1Key) = 270;
  *At<u32_be>(kDepthPassKey) = 163;

  uint32_t chunks[kDefaultStateChunks] = {};
  uint32_t chunk_count = 0;
  for (const StateStep& step : kDefaultStateSteps) {
    switch (step.kind) {
      case StateStep::kOpenChunk:
        game::CommandListOpenChunk(g, list);
        continue;
      case StateStep::kCloseChunk:
        game::CommandListCloseChunk(list);
        continue;
      case StateStep::kRecordConstants:
        g.CallVirtual(service, GraphicsServiceRecordSlots::kRecordConstants, list);
        continue;
      case StateStep::kRecordSamplers:
        g.CallVirtual(service, GraphicsServiceRecordSlots::kRecordSamplers, list);
        continue;
      case StateStep::kBlock: {
        game::ClearItem* clear = At<game::ClearItem>(
            game::CommandListTakeBytes(g, list, uint32_t(sizeof(game::ClearItem)), false));
        clear->z = 0.0f;
        clear->stencil = 0;
        clear->color = 0xFF000000u;  // Opaque black.
        clear->rect_count = 0;
        clear->unknown_0 = 0;  // No rectangles.
        clear->flags = 49;
        continue;
      }
      default:
        break;
    }
    u32_be* slot = At<u32_be>(game::CommandListTake(g, list, 1));
    switch (step.kind) {
      case StateStep::kChunk:
        reinterpret_cast<guest::u16_be*>(slot)[1] = uint16_t(kChunkHeaderKind);
        slot[1] = 0;
        chunks[chunk_count++] = AddressOf(slot);
        break;
      case StateStep::kWords:
        for (uint32_t i = 0; i < step.count; i++) {
          slot[i] = step.words[i];
        }
        break;
      case StateStep::kSamplerBias: {
        // Through double: a signaling NaN comes out quiet.
        const float bias = float(double(float(*At<guest::f32_be>(kSamplerBiasValue))));
        slot[0] = step.words[0];
        slot[1] = 28;
        *reinterpret_cast<guest::f32_be*>(&slot[2]) = bias;
        break;
      }
      case StateStep::kVertexShader:
        slot[0] = game::SharedVertexShader(0);
        break;
      case StateStep::kPixelShader:
        slot[0] = game::SharedPixelShader(0);
        break;
      default:
        break;
    }
  }

  for (const ChunkSubmit& submit : kDefaultStateSubmits) {
    g.ctx.f1.f64 = 0.0;  // The depth.
    g.CallVirtual(queue, game::RenderQueueSlots::kSubmit, chunks[submit.chunk], submit.key);
  }
  game::SceneTargetRecordPasses(g, At<game::SceneTarget>(*At<u32_be>(kSceneTarget)), list, 150, 600,
                                121);
  game::RecordPrimitiveReset(g);
}

// RenderService::OnEvent (its run-loop listener, sub_82098ED0): on event 1
// (quit) its set-up's renderer gets message 1 (slot 2), then its tick
// handler 18 and listener 5 come off the run loop.
void RenderServiceOnEvent(Guest& g, RenderService* service, RunLoop* loop, const u32_be* event) {
  constexpr uint32_t kGetRendererSlot = 1;
  constexpr uint32_t kMessageSlot = 2;
  guest::StackFrame frame(g.ctx, 112);
  if (*event != 1) {
    return;
  }
  u32_be* word = At<u32_be>(frame.Local(80));
  *word = *event;
  const uint32_t renderer = g.CallVirtual(At<void>(service->interface), kGetRendererSlot);
  g.CallVirtual(At<void>(renderer), kMessageSlot, word);
  *word = 18;
  g.CallVirtual(loop, RunLoop::kRemoveTickHandlerSlot, word);
  *word = 5;
  g.CallVirtual(loop, RunLoop::kRemoveListenerSlot, word);
}

// Scene::Update (the scene's tick handler, sub_82098DF0): flips its command
// list to the other buffer and resets it, flips the game's current buffer
// index (0x82973024), then flips the render queue and clears what it
// recorded.
void SceneUpdate(Guest& g, RenderService* scene) {
  guest::StackFrame frame(g.ctx, 112);
  game::CommandListFlip(&scene->device);
  game::CommandListReset(&scene->device);
  game::CommandListFlipBufferIndex();
  g.CallVirtual(&scene->queue, game::RenderQueueClassSlots::kFlip);
  g.CallVirtual(&scene->queue, game::RenderQueueClassSlots::kClearRecording);
}

// Scene::Draw (the scene's frame listener, sub_82098E68): takes the frame
// driver's device from its interface, clears the device's state, and has
// the render queue draw the frame onto it. The original's two calls to an
// empty function (sub_821611F0) around the draw are left out.
void SceneDraw(Guest& g, RenderService* scene, uint32_t frame_driver, uint32_t frame) {
  constexpr uint32_t kFrameDriverDeviceSlot = 3;  // The interface's device (sub_82091B50).
  guest::StackFrame stack(g.ctx, 112);
  const uint32_t device = g.CallVirtual(At<void>(frame_driver), kFrameDriverDeviceSlot);
  game::VideoOutputResetState(g, At<game::DisplaySettings>(device));
  g.CallVirtual(&scene->queue, game::RenderQueueClassSlots::kRender, frame, device);
}

}  // namespace

// Scene::Update and Scene::Draw. Called from their wrappers
// (src/hooks/title_screen.cpp, src/subtick/game_messages.cpp).
void game::app::UpdateScene(Guest& g, uint32_t scene) { SceneUpdate(g, At<RenderService>(scene)); }

void game::app::DrawScene(Guest& g, uint32_t scene, uint32_t frame_driver, uint32_t frame) {
  SceneDraw(g, At<RenderService>(scene), frame_driver, frame);
}

extern "C" GUEST_FUNC(sub_820967A0) {
  SBX_FRAMEWORK_FALLBACK(sub_820967A0)
  BootGraphicsService(g, At<GraphicsService>(ctx.r3.u32));
}

// GraphicsService::FlipWorkMemory (slot 2): the draw work memory's flip.
extern "C" GUEST_FUNC(sub_82096700) {
  SBX_FRAMEWORK_FALLBACK(sub_82096700)
  game::FlipDrawWorkMemory();
}

// GraphicsService::OnEvent (slot 3): r4 the run loop, r5 the event's address.
extern "C" GUEST_FUNC(sub_82096708) {
  SBX_FRAMEWORK_FALLBACK(sub_82096708)
  GraphicsServiceOnEvent(g, At<RunLoop>(ctx.r4.u32), At<u32_be>(ctx.r5.u32));
}

// The graphics service's listener 8 and tick handler 20: its own slots 3
// and 2 (the rest passed on).
extern "C" GUEST_FUNC(sub_82096808) {
  SBX_FRAMEWORK_FALLBACK(sub_82096808)
  g.CallVirtual(At<void>(ctx.r3.u32), GraphicsServiceSlots::kOnEvent);
}

extern "C" GUEST_FUNC(sub_82096838) {
  SBX_FRAMEWORK_FALLBACK(sub_82096838)
  g.CallVirtual(At<void>(ctx.r3.u32), GraphicsServiceSlots::kFlipWorkMemory);
}

// GraphicsService::RecordSamplers: r4 the command list.
extern "C" GUEST_FUNC(sub_82096518) {
  SBX_FRAMEWORK_FALLBACK(sub_82096518)
  RecordGraphicsSamplers(g, ctx.r4.u32);
}

// GraphicsService::RecordDefaultStates (slot 1).
extern "C" GUEST_FUNC(sub_82096900) {
  SBX_FRAMEWORK_FALLBACK(sub_82096900)
  RecordDefaultStates(g, At<GraphicsService>(ctx.r3.u32));
}

// GraphicsService::RecordConstants (slot 5): r4 the command list.
extern "C" GUEST_FUNC(sub_82096848) {
  SBX_FRAMEWORK_FALLBACK(sub_82096848)
  RecordGraphicsConstants(g, ctx.r4.u32);
}

// RenderService::OnEvent: r4 the run loop, r5 the event's address. Its
// deleting destructor (slot 0): r4 the flags.
extern "C" GUEST_FUNC(sub_82098ED0) {
  SBX_FRAMEWORK_FALLBACK(sub_82098ED0)
  RenderServiceOnEvent(g, At<RenderService>(ctx.r3.u32), At<RunLoop>(ctx.r4.u32),
                       At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82098F70) {
  SBX_FRAMEWORK_FALLBACK(sub_82098F70)
  const uint32_t service = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  DestroyRenderService(g, At<RenderService>(service));
  ctx.r3.u64 = DeleteIfFlagged(g, service, flags);
}

// --- The pool makers' tasks ---

namespace {

// What a pool maker creates: a skinning (kind 0, 48 bytes of set-up at +8) or
// morph (kind 1, 128 bytes at +56) task, and a job that runs it, handed to
// the worker pool at once. The engine's skin and morph code does the work.
// A skinning task's set-up (model.h's, copied into the task): the step is
// picked by its kind and vertex format.
using game::SkinningSetUp;

struct PoolTask {
  static constexpr uint32_t kVtable = 0x82002840;
  static constexpr uint32_t kBaseVtable = 0x82002808;
  static constexpr uint32_t kRun = 0x82095798;  // The job delegate's target: its slot 4.
  static constexpr uint32_t kSkin = 0;
  static constexpr uint32_t kMorph = 1;

  u32_be vtable;
  uint8_t done;
  uint8_t unknown_5[3];
  SkinningSetUp skin_set_up;
  uint8_t morph_set_up[128];
  DelegateJob job;
  u32_be kind;
};
GUEST_SIZE(PoolTask, 224);
GUEST_OFFSET(PoolTask, skin_set_up, 8);
GUEST_OFFSET(PoolTask, morph_set_up, 56);
GUEST_OFFSET(PoolTask, job, 184);
GUEST_OFFSET(PoolTask, kind, 220);

// PoolTask::PoolTask (sub_820ACA00 skin, sub_820ACB60 morph): the job's
// result word is copied from the original's 176-byte frame (+100), a word it
// never writes.
void ConstructPoolTask(Guest& g, PoolTask* task, uint32_t pool, uint32_t set_up, uint32_t kind) {
  constexpr uint32_t kAddJobSlot = 1;
  constexpr uint32_t kFrameBytes = 176;
  constexpr uint32_t kUnwrittenWord = 100;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  task->done = 0;
  task->vtable = PoolTask::kVtable;
  PoolJob& job = task->job.job;
  job.vtable = PoolJob::kVtable;
  job.second_vtable = PoolJob::kSecondVtable;
  job.unknown_8 = 0;
  job.state = 0;
  job.unknown_16 = 0;
  job.unknown_17 = 1;
  job.unknown_18 = 0;
  task->job.call.vtable = Delegate::kVtable;
  task->job.call.object = 0;
  task->job.call.function = 0;
  if (kind == PoolTask::kSkin) {
    renderer::Memcpy(g, AddressOf(&task->skin_set_up), set_up, uint32_t(sizeof(task->skin_set_up)));  // memcpy
  } else {
    renderer::Memcpy(g, AddressOf(task->morph_set_up), set_up,
                     uint32_t(sizeof(task->morph_set_up)));
  }
  task->kind = kind;
  job.result = *At<u32_be>(frame.Local(kUnwrittenWord));
  task->job.call.function = PoolTask::kRun;
  task->job.call.object = AddressOf(task);
  g.CallVirtual(At<void>(pool), kAddJobSlot, &job, 1u);
}

// PoolMaker::Make (slot 1, sub_820AC858 skin, sub_820AC7A8 morph): a new task
// on the maker's pool, 0 when there's no memory.
uint32_t MakePoolTask(Guest& g, const PoolMaker* maker, uint32_t set_up, uint32_t kind) {
  guest::StackFrame frame(g.ctx, 112);
  PoolTask* task = At<PoolTask>(OperatorNew(g, uint32_t(sizeof(PoolTask))));
  if (task == nullptr) {
    return 0;
  }
  ConstructPoolTask(g, task, maker->pool, set_up, kind);
  return AddressOf(task);
}

// Skinning::Run: the CPU skinning step for the set-up's kind (5 with its
// format 6, 7 or 8; 9; 10); the steps (vector unit code) stay recompiled.
void RunSkinning(Guest& g, SkinningSetUp* set_up) {
  const SkinningSetUp* kinds = set_up;
  if (kinds->kind == 5) {
    switch (uint32_t(kinds->format)) {
      case 6:
        game::SkinPositions(g, set_up);
        break;
      case 7:
        game::SkinTwoStreams(g, set_up);
        break;
      case 8:
        game::SkinWideSecondStream(g, set_up);
        break;
      default:
        break;
    }
    return;
  }
  if (kinds->kind == 9) {
    game::SkinPositionAndNormal(g, set_up);
  } else if (kinds->kind == 10) {
    game::SkinPositionAndTwoVectors(g, set_up);
  }
}

// PoolTask::Run (slot 4): the engine's skinning or morph on its set-up.
void RunPoolTask(Guest& g, PoolTask* task) {
  if (task->kind == PoolTask::kSkin) {
    RunSkinning(g, &task->skin_set_up);
  } else {
    game::MorphBlend(g, At<game::Morph>(AddressOf(task->morph_set_up)));  // Morph (engine)
  }
}

}  // namespace

// PoolTask::PoolTask: r4 the worker pool, r5 the set-up.
extern "C" GUEST_FUNC(sub_820ACA00) {
  SBX_FRAMEWORK_FALLBACK(sub_820ACA00)
  PoolTask* task = At<PoolTask>(ctx.r3.u32);
  ConstructPoolTask(g, task, ctx.r4.u32, ctx.r5.u32, PoolTask::kSkin);
  ctx.r3.u64 = AddressOf(task);
}

extern "C" GUEST_FUNC(sub_820ACB60) {
  SBX_FRAMEWORK_FALLBACK(sub_820ACB60)
  PoolTask* task = At<PoolTask>(ctx.r3.u32);
  ConstructPoolTask(g, task, ctx.r4.u32, ctx.r5.u32, PoolTask::kMorph);
  ctx.r3.u64 = AddressOf(task);
}

// The pool makers' Make (slot 1): r3 the maker, r4 the set-up.
extern "C" GUEST_FUNC(sub_820AC858) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC858)
  ctx.r3.u64 = MakePoolTask(g, At<PoolMaker>(ctx.r3.u32), ctx.r4.u32, PoolTask::kSkin);
}

extern "C" GUEST_FUNC(sub_820AC7A8) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC7A8)
  ctx.r3.u64 = MakePoolTask(g, At<PoolMaker>(ctx.r3.u32), ctx.r4.u32, PoolTask::kMorph);
}

// PoolTask::Run (slot 4), Wait (slot 1: its job's), IsDone and SetDone
// (slots 2 and 3, also the base's).
extern "C" GUEST_FUNC(sub_820AC908) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC908)
  RunPoolTask(g, At<PoolTask>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820AC928) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC928)
  JobWait(g, &At<PoolTask>(ctx.r3.u32)->job.job);
}

extern "C" GUEST_FUNC(sub_820AC930) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC930)
  ctx.r3.u64 = At<PoolTask>(ctx.r3.u32)->done;
}

extern "C" GUEST_FUNC(sub_820AC938) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC938)
  At<PoolTask>(ctx.r3.u32)->done = 1;
}

// The deleting destructors (r4 the flags): the task's base (vtable
// 0x82002808) and the task's own, whose job goes back to its bases first.
extern "C" GUEST_FUNC(sub_820AC948) {
  SBX_FRAMEWORK_FALLBACK(sub_820AC948)
  const uint32_t task = ctx.r3.u32;
  At<PoolTask>(task)->vtable = PoolTask::kBaseVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, task, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820ACAE8) {
  SBX_FRAMEWORK_FALLBACK(sub_820ACAE8)
  const uint32_t task = ctx.r3.u32;
  DestroyDelegateJob(&At<PoolTask>(task)->job);
  At<PoolTask>(task)->vtable = PoolTask::kBaseVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, task, ctx.r4.u32);
}

// Skinning::Run: r3 the set-up.
void game::app::SkinningRun(Guest& g, SkinningSetUp* set_up) { RunSkinning(g, set_up); }

extern "C" GUEST_FUNC(sub_82571858) {
  SBX_FRAMEWORK_FALLBACK(sub_82571858)
  game::app::SkinningRun(g, At<SkinningSetUp>(ctx.r3.u32));
}

// WorkerPool::Run (virtual 1): r3 the pool.
extern "C" GUEST_FUNC(sub_82095FD8) {
  SBX_FRAMEWORK_FALLBACK(sub_82095FD8)
  WorkerRun(g, At<WorkerPool>(ctx.r3.u32));
}
