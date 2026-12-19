// The title in SBX's guest memory (--sbx_memory, the cut's step 5): the
// image from the image map (ASSETS/IMAGE/SBX.image), the kernel's variables
// the image imports, the module record, the title and system processes, and
// the function table the generated code's indirect calls read. With it, every
// guest thread runs on SBX's memory and ReXGlue's is left to ReXGlue.

#pragma once

#include "game/guest_types.h"
#include "guest.h"
#include "guest/kernel/objects.h"

#include <cstdint>
#include <filesystem>

namespace guest::kernel::title {

// Makes SBX's guest memory and puts the title in it, before any guest code
// runs (the image is loaded by ReXGlue and the game hasn't started). With
// --sbx_memory off, or its needs unmet, or anything missing, it logs why and
// the game stays on ReXGlue's memory. True when the game runs on SBX's.
bool Start(const std::filesystem::path& assets);

// The records in SBX's memory (0 before Start).
uint32_t TitleProcess();
uint32_t SystemProcess();
uint32_t ThreadObjectType();
uint32_t EventObjectType();
uint32_t TimerObjectType();

// The image's main thread: its stack size and entry point (the image map's).
uint32_t StackSize();
uint32_t EntryPoint();

// The function table's function for a code address (any function the game
// can call by address, the import thunks among them), or null: none there,
// or SBX's memory isn't made.
PPCFunc* TableFunction(uint32_t address);

// An object type record (OBJECT_TYPE): the kernel's routines for the kind,
// none here; only its pool tag is set.
struct ObjectTypeRecord {
  u32_be allocate;
  u32_be free;
  uint8_t unknown_8[0x10];
  u32_be pool_tag;
};
GUEST_SIZE(ObjectTypeRecord, 0x1C);
GUEST_OFFSET(ObjectTypeRecord, pool_tag, 0x18);

// The loader's record of the image (LDR_DATA_TABLE_ENTRY): what the module
// handle variable points at.
struct ModuleRecord {
  game::ListLink load_order;
  game::ListLink memory_order;
  game::ListLink initialization_order;
  u32_be dll_base;
  u32_be image_base;
  u32_be image_size;
  uint8_t unknown_24[0x10];  // the image's full and short names
  u32_be flags;
  u32_be full_image_size;
  u32_be entry_point;
  u16_be load_count;
  u16_be module_index;
  u32_be dll_base_original;
  u32_be checksum;
  u32_be load_flags;
  u32_be time_date_stamp;
  u32_be loaded_imports;
  u32_be header;  // the image's header (RtlImageXexHeaderField reads it)
  u32_be closure_root;
  u32_be traversal_parent;
};
GUEST_SIZE(ModuleRecord, 0x64);
GUEST_OFFSET(ModuleRecord, entry_point, 0x3C);
GUEST_OFFSET(ModuleRecord, header, 0x58);

// The image's header as the loader keeps it: the magic, then the optional
// fields' keys with their values (a key's low byte 0: the value is the word;
// 1: the word is the field; else the field's bytes are at the word's offset
// from the header).
struct ImageHeader {
  u32_be magic;  // "XEX2"
  u32_be module_flags;
  u32_be header_size;
  u32_be reserved;
  u32_be security_offset;
  u32_be field_count;
};
GUEST_SIZE(ImageHeader, 24);

struct ImageHeaderField {
  u32_be key;
  u32_be value;
};
GUEST_SIZE(ImageHeaderField, 8);

// The kernel's time stamp bundle: its +16 counts milliseconds since start,
// kept current by a host thread.
struct TimeStampBundle {
  be<uint64_t> interrupt_time;
  be<uint64_t> system_time;
  u32_be tick_count;
  u32_be unknown_14;
};
GUEST_SIZE(TimeStampBundle, 24);
GUEST_OFFSET(TimeStampBundle, tick_count, 16);

// The kernel's version (XboxKrnlVersion).
struct KernelVersion {
  u16_be major;
  u16_be minor;
  u16_be build;
  uint8_t qfe_high;
  uint8_t qfe_low;
};
GUEST_SIZE(KernelVersion, 8);

}  // namespace guest::kernel::title
