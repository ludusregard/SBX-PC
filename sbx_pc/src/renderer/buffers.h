// The vertex and index buffers draws use, and where their data comes from.

#pragma once

#include "game/guest_types.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace renderer {

// memcpy (sub_8258CB90) with the buffer tracking below: guest addresses; `to` back.
uint32_t Memcpy(guest::Guest& g, uint32_t to, uint32_t from, uint32_t size);

bool Buffers_Logging();

// Render thread: the buffer objects commands 11 and 12 bind.
void Buffers_OnCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t count);

// Render thread: sequence of the newest memcpy write into [physical,
// physical + size), 0 if none. A range read at sequence S is stale only if
// this returns more than S.
uint64_t Buffers_NewestWrite(uint32_t physical, uint32_t size);
// Any thread: a guest write made outside the library's memcpy, so the mirrors
// copy the range again. Non-physical addresses are ignored.
void Buffers_RecordWrite(uint32_t address, uint32_t size, uint32_t caller);

uint64_t Buffers_Sequence();
// Render thread: what memcpy wrote into [physical, physical + size).
struct Buffers_Coverage {
  uint64_t bytes = 0, newest = 0;
  uint32_t newest_caller = 0, first_caller = 0;
};
Buffers_Coverage Buffers_CoverageOf(uint32_t physical, uint32_t size);
// Render thread: ranges memcpy wrote since the last call, appended to `out`.
void Buffers_TakeNewWrites(std::vector<std::pair<uint32_t, uint32_t>>& out);
// Render thread (--native_renderer_mirror_by_tick): once collecting, the same
// writes are kept for the mirrors until taken.
void Buffers_CollectMirrorWrites();
void Buffers_TakeMirrorWrites(std::vector<std::pair<uint32_t, uint32_t>>& out);
// Render thread: keep memcpy segments for NewestWrite/CoverageOf. Writes made
// while off are missing from their answers.
void Buffers_KeepSegments(bool keep);

// Render thread, logging only.
void Buffers_OnMirror(uint32_t physical, uint32_t size, bool index);

bool Buffers_LogPhysicalWrites();
// Render thread, logging only. is_texture: whether a physical range overlaps
// a cached texture.
void Buffers_OnFrameStart(const std::function<bool(uint32_t, uint32_t)>& is_texture);
void Buffers_OnFrameEnd();
void Buffers_OnDrawnRange(uint32_t physical, uint32_t size, bool index);

}  // namespace renderer
