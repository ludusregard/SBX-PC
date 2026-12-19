// The command list (--native_memory): its set-up and release, the chunks
// draws are recorded in, and the allocations: slots taken in order from the
// list's buffer; a full list prints a debug message and gives 0.

#include "game/command_list.h"

#include "game/memory.h"
#include "game/render_services.h"

namespace game {

namespace {

using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kSlotBytes = 16;
constexpr uint32_t kResolveSlots = 5;
constexpr uint32_t kVertexBytes = 24;
constexpr uint32_t kListFullMessage = 0x82068E88;  // "Packet::Get Packet Over!!!\n"
constexpr uint32_t kChunkOpenMessage = 0x82068E64;  // "Packet::Transaction_Begin Error \n"

uint32_t SlotsFor(uint32_t bytes) { return (bytes + kSlotBytes - 1) / kSlotBytes; }

// The command before the data; a full list gives none, and then nothing is written.
void PutCommand(Guest& g, CommandList* list, uint32_t kind, uint32_t count) {
  if (Command* command = At<Command>(CommandListTake(g, list, 1))) {
    command->count = count;
    command->command = kind;
  }
}

void DeleteArray(Guest& g, uint32_t block) {
  g.Call(sub_8258C940, block);  // operator delete[]
}

}  // namespace

void CommandListConstruct(CommandList* list) {
  list->vtable = CommandList::kVtable;
  list->half = 0;
  list->slot_limit = 0;
  list->slots_used = 0;
  list->free_start = 0;
  list->buffer = 0;
  list->chunk_open = 0;
  list->halves[0] = 0;
  list->halves[1] = 0;
}

void CommandListRelease(Guest& g, CommandList* list) {
  list->vtable = CommandList::kVtable;
  if (list->buffer != 0) {
    DeleteArray(g, list->buffer);
    list->buffer = 0;
  }
  list->halves[0] = 0;
  list->halves[1] = 0;
}

bool CommandListInit(Guest& g, CommandList* list, uint32_t slots) {
  if (list->buffer != 0) {
    DeleteArray(g, list->buffer);
    list->buffer = 0;
  }
  list->halves[0] = 0;
  list->halves[1] = 0;
  if ((slots & 1) != 0) {
    slots++;
  }
  // operator new[]'s size check: too many slots asks for 0xFFFFFFFF bytes.
  const uint32_t bytes = slots > 0x0FFFFFFF ? 0xFFFFFFFF : slots * kSlotBytes;
  const uint32_t buffer = g.Call(sub_8258C0C0, bytes);  // operator new[]
  const uint32_t half_slots = slots / 2;
  list->slot_limit = half_slots;
  list->buffer = buffer;
  list->halves[0] = buffer;
  list->halves[1] = buffer + half_slots * kSlotBytes;
  list->last_slots_used = 0;
  list->slots_used = 0;
  // The half being recorded stays; the next chunk starts at its beginning.
  const u32_be* halves = list->halves;
  list->free_start = halves[list->half];
  return true;
}

void CommandListOpenChunk(Guest& g, CommandList* list) {
  if (list->chunk_open != 0) {
    return;
  }
  const uint32_t start = list->free_start;
  list->chunk_start = start;
  list->next_slot = start;
  list->unknown_48 = start;
  list->chunk_end = start;
  u32_be* open_chunks = At<u32_be>(kOpenChunks);
  if (*open_chunks != 0) {
    g.Call(sub_82586A00, kChunkOpenMessage);  // the debug print
  }
  list->chunk_open = 1;
  *open_chunks += 1;
}

void CommandListCloseChunk(CommandList* list) {
  if (list->chunk_open == 0) {
    return;
  }
  list->chunk_open = 0;
  list->free_start = list->next_slot;
  list->chunk_end = list->next_slot;
  *At<u32_be>(kOpenChunks) -= 1;
}

int32_t CommandListChunkSlots(const CommandList* list) {
  return int32_t(list->chunk_end - list->chunk_start) >> 4;
}

uint32_t CommandListTake(Guest& g, CommandList* list, uint32_t count) {
  const uint32_t used = list->slots_used + count;
  if (used >= list->slot_limit) {
    g.Call(sub_82586A00, kListFullMessage);  // the debug print
    return 0;
  }
  const uint32_t slot = list->next_slot;
  list->slots_used = used;
  list->next_slot = slot + count * kSlotBytes;
  return slot;
}

uint32_t CommandListTakeVertices(Guest& g, CommandList* list, uint32_t count, bool with_command) {
  const uint32_t slots = SlotsFor(count * kVertexBytes);
  if (with_command) {
    PutCommand(g, list, kCommandVertices, count);
  }
  return CommandListTake(g, list, slots);
}

uint32_t CommandListTakeBytes(Guest& g, CommandList* list, uint32_t bytes, bool with_command) {
  const uint32_t slots = SlotsFor(bytes);
  if (with_command) {
    PutCommand(g, list, kCommandBytes, slots);
  }
  return CommandListTake(g, list, slots);
}

uint32_t CommandListTakeResolve(Guest& g, CommandList* list, bool with_command) {
  if (with_command) {
    PutCommand(g, list, kCommandResolve, kResolveSlots);
  }
  return CommandListTake(g, list, kResolveSlots);
}

void CommandListFlip(CommandList* list) { list->half = list->half ^ 1; }

void CommandListReset(CommandList* list) {
  const uint32_t used = list->slots_used;
  list->slots_used = 0;
  list->last_slots_used = used;
  list->free_start = list->halves[list->half];
}

void CommandListFlipBufferIndex() {
  constexpr uint32_t kBufferIndex = 0x82973024;  // Writable.
  u32_be& index = *At<u32_be>(kBufferIndex);
  index = index == 1 ? 0 : 1;
}

}  // namespace game

namespace {

using game::CommandList;
using game::memory::On;
using guest::At;
using guest::Guest;

}  // namespace

#define SBX_COMMAND_LIST_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// CommandList::AllocateSlots: r3 the list, r4 the count
extern "C" REX_FUNC(sub_82572638) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572638)
  ctx.r3.u64 = game::CommandListTake(g, At<CommandList>(ctx.r3.u32), ctx.r4.u32);
}

// CommandList::AllocateVertices: r3 the list, r4 the count, r5 (a byte) with the command
extern "C" REX_FUNC(sub_825726A0) {
  SBX_COMMAND_LIST_FALLBACK(sub_825726A0)
  ctx.r3.u64 = game::CommandListTakeVertices(g, At<CommandList>(ctx.r3.u32), ctx.r4.u32,
                                             uint8_t(ctx.r5.u32) != 0);
}

// CommandList::AllocateBytes: r3 the list, r4 the bytes, r5 (a byte) with the command
extern "C" REX_FUNC(sub_82572730) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572730)
  ctx.r3.u64 = game::CommandListTakeBytes(g, At<CommandList>(ctx.r3.u32), ctx.r4.u32,
                                          uint8_t(ctx.r5.u32) != 0);
}

// CommandList::AllocateResolve: r3 the list, r4 (a byte) with the command
extern "C" REX_FUNC(sub_825727C8) {
  SBX_COMMAND_LIST_FALLBACK(sub_825727C8)
  ctx.r3.u64 = game::CommandListTakeResolve(g, At<CommandList>(ctx.r3.u32),
                                            uint8_t(ctx.r4.u32) != 0);
}

// CommandList::CommandList: r3 the list, left as is.
extern "C" REX_FUNC(sub_825724F8) {
  SBX_COMMAND_LIST_FALLBACK(sub_825724F8)
  game::CommandListConstruct(At<CommandList>(ctx.r3.u32));
}

// CommandList::~CommandList: r3 the list.
extern "C" REX_FUNC(sub_82572860) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572860)
  game::CommandListRelease(g, At<CommandList>(ctx.r3.u32));
}

// CommandList's deleting destructor (vtable slot 0): r3 the list, r4 the flags.
extern "C" REX_FUNC(sub_82572998) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572998)
  CommandList* list = At<CommandList>(ctx.r3.u32);
  game::CommandListRelease(g, list);
  if ((ctx.r4.u32 & 1) != 0) {
    g.Call(sub_8258C868, list);  // operator delete
  }
  ctx.r3.u64 = guest::AddressOf(list);
}

// CommandList::Init: r3 the list, r4 the slots; 1.
extern "C" REX_FUNC(sub_825728C0) {
  SBX_COMMAND_LIST_FALLBACK(sub_825728C0)
  ctx.r3.u64 = game::CommandListInit(g, At<CommandList>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// CommandList::OpenChunk: r3 the list.
extern "C" REX_FUNC(sub_82572568) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572568)
  game::CommandListOpenChunk(g, At<CommandList>(ctx.r3.u32));
}

// CommandList::CloseChunk: r3 the list.
extern "C" REX_FUNC(sub_825725E8) {
  SBX_COMMAND_LIST_FALLBACK(sub_825725E8)
  game::CommandListCloseChunk(At<CommandList>(ctx.r3.u32));
}

// CommandList::ChunkSlots: r3 the list.
extern "C" REX_FUNC(sub_82572620) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572620)
  ctx.r3.u64 = uint64_t(int64_t(game::CommandListChunkSlots(At<CommandList>(ctx.r3.u32))));
}

// CommandList::Flip and Reset: r3 the list.
extern "C" REX_FUNC(sub_82572558) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572558)
  game::CommandListFlip(At<CommandList>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82572530) {
  SBX_COMMAND_LIST_FALLBACK(sub_82572530)
  game::CommandListReset(At<CommandList>(ctx.r3.u32));
}

// The buffer index flip.
extern "C" REX_FUNC(sub_825770B8) {
  SBX_COMMAND_LIST_FALLBACK(sub_825770B8)
  game::CommandListFlipBufferIndex();
}
