// The graphics library's command list: draws and state are recorded into
// 16-byte slots, taken in order and given back all at once each frame.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

// The buffer is split in two halves, one recorded while the other is drawn.
// Draws are recorded in chunks: OpenChunk marks where one starts, CloseChunk
// where it ends.
struct CommandList {
  static constexpr uint32_t kVtable = 0x82068E60;

  guest::u32_be vtable;
  guest::u32_be half;        // the half being recorded (0 or 1)
  guest::u32_be slot_limit;  // a take must stay below it (a half's slots)
  guest::u32_be slots_used;
  guest::u32_be last_slots_used;  // the slots the half held when Reset last ran (cleared by Init)
  guest::u32_be buffer;      // operator new[]'d by Init
  guest::u32_be halves[2];
  guest::u32_be free_start;   // where the next chunk starts
  guest::u32_be chunk_start;  // the open (or last) chunk's first slot
  guest::u32_be chunk_end;    // the last chunk's end
  guest::u32_be next_slot;    // where the next take starts
  guest::u32_be unknown_48;   // set to the chunk's start when it opens
  uint8_t chunk_open;
  uint8_t unknown_53[3];
};
GUEST_SIZE(CommandList, 56);
GUEST_OFFSET(CommandList, slot_limit, 8);
GUEST_OFFSET(CommandList, slots_used, 12);
GUEST_OFFSET(CommandList, buffer, 20);
GUEST_OFFSET(CommandList, free_start, 32);
GUEST_OFFSET(CommandList, next_slot, 44);
GUEST_OFFSET(CommandList, chunk_open, 52);

// The chunks open on every list ([each] a word; a second open prints a warning).
constexpr uint32_t kOpenChunks = 0x8296E188;

// The command kinds the allocations put before their data.
constexpr uint32_t kCommandBytes = 21;
constexpr uint32_t kCommandVertices = 5;
constexpr uint32_t kCommandResolve = 25;

// `count` slots; 0 (and a debug message) when the list is full.
uint32_t CommandListTake(guest::Guest& g, CommandList* list, uint32_t count);
// Room for `count` 24-byte vertices, after a vertices command if `with_command`.
uint32_t CommandListTakeVertices(guest::Guest& g, CommandList* list, uint32_t count,
                                 bool with_command);
// Room for `bytes`, after a bytes command if `with_command`.
uint32_t CommandListTakeBytes(guest::Guest& g, CommandList* list, uint32_t bytes,
                              bool with_command);
// A resolve's 80 bytes, after a resolve command if `with_command`.
uint32_t CommandListTakeResolve(guest::Guest& g, CommandList* list, bool with_command);

void CommandListConstruct(CommandList* list);
// The list's buffer freed (operator delete[]) and the halves cleared.
void CommandListRelease(guest::Guest& g, CommandList* list);
// A new buffer of `slots` (rounded up to even), split in two halves.
bool CommandListInit(guest::Guest& g, CommandList* list, uint32_t slots);
void CommandListOpenChunk(guest::Guest& g, CommandList* list);
// CommandList::Flip (sub_82572558): the other half is recorded next.
void CommandListFlip(CommandList* list);
// CommandList::Reset (sub_82572530): the half being recorded starts empty.
void CommandListReset(CommandList* list);
// The buffer index flip (sub_825770B8): 0x82973024 goes 1 to 0, else to 1.
void CommandListFlipBufferIndex();
void CommandListCloseChunk(CommandList* list);
// The last chunk's slots.
int32_t CommandListChunkSlots(const CommandList* list);

// FramePasses::RecordPrimitiveReset (sub_8256F510, scenery_lists.cpp): a chunk that puts the
// primitive states back.
void RecordPrimitiveReset(guest::Guest& g);

struct SceneTarget;
// SceneTarget::RecordPasses (sub_8209B4F0, app_start_up.cpp): the frame's passes by the target's mode.
void SceneTargetRecordPasses(guest::Guest& g, SceneTarget* target, CommandList* list,
                             uint32_t targets_key, uint32_t texture_key, uint32_t frame_key);

}  // namespace game
