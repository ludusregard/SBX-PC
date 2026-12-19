// The title in SBX's guest memory (title.h).

#include "guest/kernel/title.h"

#include "base/log.h"
#include "base/settings.h"
#include "guest.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/memory_link.h"
#include "guest/memory.h"
#include "launcher/game_data.h"
#include "launcher/image_map.h"
#include "system/call_table.h"
#include "system/image_map.h"
#include "system/tables.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

SBX_SETTING_BOOL(sbx_memory_host_protection, true, "Overrides", "System",
                 "With sbx_memory: the game's page protections are applied to the host's pages "
                 "too (no access and read only). Off, every committed page reads and writes on "
                 "the host (page 0 and the stacks' guard pages excepted); the game is still "
                 "answered its protections.",
                 sbx::kRestart);

namespace guest::kernel::title {

namespace {

using guest::kProtectRead;
using guest::kProtectWrite;

constexpr uint32_t kImageBase = uint32_t(REX_IMAGE_BASE);
constexpr uint32_t kImageSize = uint32_t(REX_IMAGE_SIZE);
constexpr uint32_t kCodeBase = uint32_t(REX_CODE_BASE);
constexpr uint32_t kCodeSize = uint32_t(REX_CODE_SIZE);
constexpr uint32_t kThunkReserve = uint32_t(REX_THUNK_RESERVE_SIZE);
// The function table the indirect calls read: a host pointer per 4 bytes of
// code, right after the image (REX_LOOKUP_FUNC).
constexpr uint32_t kFunctionTable = kImageBase + kImageSize;
constexpr uint32_t kFunctionTableBytes = (kCodeSize + kThunkReserve) * 2;

constexpr uint32_t kImageMagic = 0x58455832;  // "XEX2"
// The header fields SBX knows from the image map's own header.
constexpr uint32_t kEntryPointField = 0x00010100;
constexpr uint32_t kImageBaseField = 0x00010201;
constexpr uint32_t kStackSizeField = 0x00020200;
constexpr uint32_t kTlsField = 0x00020104;

// The kernel's process kinds (KeGetCurrentProcessType).
constexpr uint8_t kUserProcess = 1;
constexpr uint8_t kSystemProcess = 2;

// The command line the kernel gives a title started from its disc.
constexpr char kCommandLine[] = "\"default.xex\"";
constexpr uint32_t kCommandLineBytes = 1024;

struct Records {
  uint32_t title_process = 0;
  uint32_t system_process = 0;
  uint32_t thread_type = 0;
  uint32_t event_type = 0;
  uint32_t timer_type = 0;
  uint32_t stack_size = 0;
  uint32_t entry_point = 0;
};
Records g_records;

uint32_t RoundUp(uint32_t value, uint32_t step) { return (value + step - 1) / step * step; }

uint32_t FourCC(char a, char b, char c, char d) {
  return uint32_t(uint8_t(a)) << 24 | uint32_t(uint8_t(b)) << 16 | uint32_t(uint8_t(c)) << 8 |
         uint32_t(uint8_t(d));
}

bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>& data) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return true;
}

void SelfLink(game::ListLink* link) {
  const uint32_t address = AddressOf(link);
  link->next = address;
  link->previous = address;
}

// --- The image ---

// The image's range as the loader leaves it: one region, the sections
// committed with the map's protection. The rest (the code) is committed
// read-only and reads as 0 (fresh pages): the generated code's switches still load their
// jump table words from the code (lwzx into r0, then mtctr), though the
// switch itself picks the case and no game code reads CTR back (no mfctr), so
// the word loaded changes nothing. Before, these pages had no access and the
// first switch in recompiled code (D3D's with native_device off) faulted.
bool MapImage(Memory& memory, const launcher::ImageMap& map) {
  PageHeap* heap = memory.LookupHeap(kImageBase);
  heap->Reset();
  if (!heap->AllocFixed(kImageBase, kImageSize, 0x10000, kPageReserved | kPageCommitted,
                        kProtectRead)) {
    return false;
  }
  const uint32_t page = heap->page_size();
  for (const launcher::ImageSection& section : map.sections) {
    const uint32_t first = section.start / page * page;
    const uint32_t end = RoundUp(section.start + section.size, page);
    if (!heap->AllocFixed(first, end - first, page, kPageCommitted, kProtectRead | kProtectWrite)) {
      SBX_LOG_ERROR("memory: couldn't commit the image's {} at 0x{:08X}", section.name, first);
      return false;
    }
    uint8_t* bytes = memory.Translate(section.start);
    std::memcpy(bytes, section.bytes.data(), section.bytes.size());
    std::memset(bytes + section.bytes.size(), 0, section.size - section.bytes.size());
  }
  return true;
}

// Read-only sections made so once the variable slots are bound.
void ProtectImage(Memory& memory, const launcher::ImageMap& map) {
  PageHeap* heap = memory.LookupHeap(kImageBase);
  const uint32_t page = heap->page_size();
  for (const launcher::ImageSection& section : map.sections) {
    if (section.writable) {
      continue;
    }
    const uint32_t first = section.start / page * page;
    const uint32_t end = RoundUp(section.start + section.size, page);
    heap->Protect(first, end - first, kProtectRead);
  }
}

// The function table: every recompiled function's original, the generated
// code's named functions (xstart, the register save and restore helpers, the
// import thunks: as ReXGlue's table registers them), then SBX's native
// functions over them (the call table). While ReXGlue's runtime is made the
// result is checked against ReXGlue's table: a slot only ReXGlue's has, or
// where ReXGlue's dispatches elsewhere, takes ReXGlue's (logged), so the
// game's indirect calls go where they went.
bool FillFunctionTable(Memory& memory) {
  if (!memory.LookupHeap(kFunctionTable)
           ->AllocFixed(kFunctionTable, kFunctionTableBytes, 0x10000,
                        kPageReserved | kPageCommitted, kProtectRead | kProtectWrite)) {
    SBX_LOG_ERROR("memory: no room for the function table at 0x{:08X}", kFunctionTable);
    return false;
  }
  uint8_t* table = memory.Translate(kFunctionTable);
  std::memset(table, 0, kFunctionTableBytes);
  auto set = [table](uint32_t address, PPCFunc* function) {
    std::memcpy(table + uint64_t(address - kCodeBase) * 2, &function, sizeof(function));
  };
  auto in_table = [](uint32_t address) {
    return address - kCodeBase < kCodeSize + kThunkReserve && address % 4 == 0;
  };
  for (size_t i = 0; i < sbx::call_table::kOriginalCount; ++i) {
    const sbx::call_table::Original& original = sbx::call_table::kOriginals[i];
    if (in_table(original.address)) {
      set(original.address, original.function);
    }
  }
  size_t named = 0;
  for (size_t i = 0; i < sbx::call_table::kGeneratedNamedCount; ++i) {
    const sbx::call_table::Entry& entry = sbx::call_table::kGeneratedNamed[i];
    if (entry.function != nullptr && in_table(entry.address)) {
      set(entry.address, entry.function);
      ++named;
    }
  }
  for (size_t i = 0; i < sbx::call_table::kEntryCount; ++i) {
    const sbx::call_table::Entry& entry = sbx::call_table::kEntries[i];
    if (in_table(entry.address)) {
      set(entry.address, entry.function);
    }
  }
#ifdef SBX_OWN_MAIN
  SBX_LOG_INFO("memory: the function table holds {} recompiled functions, {} named ones of the "
               "generated code and {} native",
               sbx::call_table::kOriginalCount, named, sbx::call_table::kEntryCount);
#else
  auto get = [table](uint32_t address) {
    PPCFunc* function = nullptr;
    std::memcpy(&function, table + uint64_t(address - kCodeBase) * 2, sizeof(function));
    return function;
  };
  size_t same = 0;
  size_t only_sdk = 0;
  size_t differ = 0;
  for (uint32_t address = kCodeBase; address < kCodeBase + kCodeSize + kThunkReserve;
       address += 4) {
    PPCFunc* sdk = memory_link::SdkDispatch(address);
    PPCFunc* ours = get(address);
    if (sdk == ours) {
      same += sdk != nullptr ? 1 : 0;
      continue;
    }
    if (ours == nullptr) {
      if (only_sdk++ < 16) {
        SBX_LOG_WARN("memory: the function table's 0x{:08X} is only in ReXGlue's; ReXGlue's "
                     "taken", address);
      }
    } else if (differ++ < 16) {
      SBX_LOG_WARN("memory: the function table's 0x{:08X} differs from ReXGlue's; ReXGlue's taken",
                   address);
    }
    set(address, sdk);
  }
  SBX_LOG_INFO("memory: the function table holds {} functions ({} named ones of the generated "
               "code); {} only in ReXGlue's table taken, {} differing",
               same + only_sdk + differ, named, only_sdk, differ);
#endif
  return true;
}

// --- The kernel's records ---

void InitializeProcess(KernelProcess* process, uint8_t type, uint8_t first, uint8_t second,
                       uint8_t third) {
  process->unknown_18[0] = first;
  process->unknown_18[1] = second;
  process->unknown_18[2] = third;
  process->unknown_18[3] = 6;
  process->quantum = 60;
  process->clrdata_masked = 0;
  process->thread_count = 0;
  process->kernel_stack_size = 16 * 1024;
  process->tls_slot_bytes = 0x80;
  process->process_type = type;
  const uint32_t thread_list = AddressOf(&process->thread_list_next);
  process->thread_list_next = thread_list;
  process->thread_list_previous = thread_list;
  SelfLink(&process->list_54);
}

// The slots' bytes (4 per slot, in fours) and the taken-slot bits: the bits
// past the slots are set from the top down.
void SetProcessTls(KernelProcess* process, uint32_t slots, uint32_t raw_data_address) {
  const uint32_t padded = (slots + 3) & ~3u;
  process->tls_slot_bytes = uint16_t(4 * padded);
  process->tls_data_address = raw_data_address;
  const uint32_t full_words = padded / 32;
  for (uint32_t i = 0; i < 8; ++i) {
    if (i < full_words) {
      process->tls_free_slots[i] = 0xFFFFFFFFu;
    } else if (i == full_words) {
      const uint32_t rest = padded % 32;
      process->tls_free_slots[i] = rest != 0 ? ~0u << (32 - rest) : 0;
    } else {
      process->tls_free_slots[i] = 0;
    }
  }
}

// The image's thread local slots: from the image map's header fields when it
// has them (key 0x00020104), else as ReXGlue's loader read them from
// default.xex (none without ReXGlue's runtime: an older map, logged).
bool ImageTls(const launcher::ImageMap& map, memory_link::ImageTls* tls) {
  for (const launcher::ImageField& field : map.fields) {
    if (field.key == kTlsField && field.value.size() >= 16) {
      auto word = [&](size_t i) {
        return uint32_t(field.value[i]) << 24 | uint32_t(field.value[i + 1]) << 16 |
               uint32_t(field.value[i + 2]) << 8 | uint32_t(field.value[i + 3]);
      };
      tls->slot_count = word(0);
      tls->raw_data_address = word(4);
      tls->data_size = word(8);
      tls->raw_data_size = word(12);
      return true;
    }
  }
#ifdef SBX_OWN_MAIN
  (void)tls;
  return false;
#else
  return memory_link::SdkImageTls(tls);
#endif
}

uint32_t MakeObjectType(Memory& memory, uint32_t pool_tag) {
  const uint32_t address = memory.SystemHeapAlloc(sizeof(ObjectTypeRecord));
  if (address != 0) {
    At<ObjectTypeRecord>(address)->pool_tag = pool_tag;
  }
  return address;
}

bool MakeProcesses(Memory& memory, const launcher::ImageMap& map) {
  const uint32_t title = memory.SystemHeapAlloc(sizeof(KernelProcess));
  const uint32_t system = memory.SystemHeapAlloc(sizeof(KernelProcess));
  if (title == 0 || system == 0) {
    return false;
  }
  KernelProcess* system_process = At<KernelProcess>(system);
  InitializeProcess(system_process, kSystemProcess, 2, 5, 9);
  SetProcessTls(system_process, 32, 0);

  KernelProcess* title_process = At<KernelProcess>(title);
  InitializeProcess(title_process, kUserProcess, 0, 0, 0);
  title_process->unknown_18[0] = 10;
  title_process->unknown_18[1] = 13;
  title_process->unknown_18[2] = 17;
  if (map.stack_size != 0) {
    title_process->kernel_stack_size = std::max(RoundUp(map.stack_size, 4096), 16u * 1024);
  }
  memory_link::ImageTls tls;
  if (ImageTls(map, &tls)) {
    title_process->tls_data_size = tls.data_size;
    title_process->tls_raw_data_size = tls.raw_data_size;
    SetProcessTls(title_process, tls.slot_count, tls.raw_data_address);
  } else {
    SBX_LOG_WARN("memory: the image's thread local slots aren't known; the title has the "
                 "kernel's default");
  }
  g_records.title_process = title;
  g_records.system_process = system;
  return true;
}

// The image's header: the image map's own fields and the ones its header
// carries (entry point, base, stack size).
uint32_t MakeImageHeader(Memory& memory, const launcher::ImageMap& map) {
  struct Field {
    uint32_t key;
    std::vector<uint8_t> bytes;
  };
  auto word_bytes = [](uint32_t word) {
    return std::vector<uint8_t>{uint8_t(word >> 24), uint8_t(word >> 16), uint8_t(word >> 8),
                                uint8_t(word)};
  };
  std::vector<Field> fields = {{kEntryPointField, word_bytes(map.entry)},
                               {kImageBaseField, word_bytes(map.base)},
                               {kStackSizeField, word_bytes(map.stack_size)}};
  for (const launcher::ImageField& field : map.fields) {
    fields.push_back({field.key, field.value});
  }
  uint32_t size = uint32_t(sizeof(ImageHeader) + fields.size() * sizeof(ImageHeaderField));
  for (const Field& field : fields) {
    if ((field.key & 0xFF) > 1) {
      size += RoundUp(uint32_t(field.bytes.size()), 4);
    }
  }
  const uint32_t header = memory.SystemHeapAlloc(size);
  if (header == 0) {
    return 0;
  }
  ImageHeader* head = At<ImageHeader>(header);
  head->magic = kImageMagic;
  head->header_size = size;
  head->field_count = uint32_t(fields.size());
  uint32_t data = uint32_t(sizeof(ImageHeader) + fields.size() * sizeof(ImageHeaderField));
  for (size_t i = 0; i < fields.size(); ++i) {
    ImageHeaderField* entry =
        At<ImageHeaderField>(header + uint32_t(sizeof(ImageHeader) + i * sizeof(ImageHeaderField)));
    entry->key = fields[i].key;
    const std::vector<uint8_t>& bytes = fields[i].bytes;
    if ((fields[i].key & 0xFF) <= 1) {
      uint32_t word = 0;
      for (size_t b = 0; b < 4 && b < bytes.size(); ++b) {
        word = word << 8 | bytes[b];
      }
      entry->value = word;
    } else {
      entry->value = data;
      std::memcpy(memory.Translate(header + data), bytes.data(), bytes.size());
      data += RoundUp(uint32_t(bytes.size()), 4);
    }
  }
  return header;
}

uint32_t MakeModuleRecord(Memory& memory, const launcher::ImageMap& map) {
  const uint32_t header = MakeImageHeader(memory, map);
  const uint32_t record = memory.SystemHeapAlloc(sizeof(ModuleRecord));
  const uint32_t handle_word = memory.SystemHeapAlloc(4);
  if (header == 0 || record == 0 || handle_word == 0) {
    return 0;
  }
  ModuleRecord* module = At<ModuleRecord>(record);
  module->dll_base = 0;
  module->header = header;
  module->full_image_size = map.image_size;
  module->image_base = map.base;
  module->entry_point = map.entry;
  *At<u32_be>(handle_word) = record;
  return handle_word;
}

// Keeps the time stamp bundle's millisecond count current (every 1 ms, as
// the console's kernel does).
void StartTickCount(uint32_t bundle) {
  TimeStampBundle* stamps = At<TimeStampBundle>(bundle);
  const auto start = std::chrono::steady_clock::now();
  auto now_ms = [start] {
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count());
  };
  stamps->tick_count = now_ms();
  std::thread([stamps, now_ms] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      stamps->tick_count = now_ms();
    }
  }).detach();
}

// The kernel's variables the image imports, by ordinal (xboxkrnl.exe).
uint32_t MakeVariable(Memory& memory, uint16_t ordinal, const launcher::ImageMap& map) {
  switch (ordinal) {
    case 0x001B:  // ExThreadObjectType
      return g_records.thread_type;
    case 0x0059:  // KeDebugMonitorData: no debugger
    case 0x0266:  // KeCertMonitorData: none
      return memory.SystemHeapAlloc(4);
    case 0x00AD: {  // KeTimeStampBundle
      const uint32_t bundle = memory.SystemHeapAlloc(sizeof(TimeStampBundle));
      if (bundle != 0) {
        StartTickCount(bundle);
      }
      return bundle;
    }
    case 0x0158: {  // XboxKrnlVersion
      const uint32_t version = memory.SystemHeapAlloc(sizeof(KernelVersion));
      if (version != 0) {
        KernelVersion* v = At<KernelVersion>(version);
        v->major = 2;
        v->minor = 0xFFFF;
        v->build = 0xFFFF;
        v->qfe_high = 0x80;
        v->qfe_low = 0;
      }
      return version;
    }
    case 0x0193:  // XexExecutableModuleHandle
      return MakeModuleRecord(memory, map);
    case 0x01AE: {  // ExLoadedCommandLine
      const uint32_t text = memory.SystemHeapAlloc(kCommandLineBytes);
      if (text != 0) {
        std::memcpy(memory.Translate(text), kCommandLine, sizeof(kCommandLine) - 1);
      }
      return text;
    }
    case 0x01BE:  // VdGlobalDevice: the game's graphics library sets it
      return memory.SystemHeapAlloc(4, 32, true);
    case 0x01C0: {  // VdGpuClockInMHz
      const uint32_t clock = memory.SystemHeapAlloc(4, 32, true);
      if (clock != 0) {
        *At<u32_be>(clock) = 500;
      }
      return clock;
    }
    case 0x01C1: {  // VdHSIOCalibrationLock: a critical section, spin count 10000
      const uint32_t lock = memory.SystemHeapAlloc(sizeof(CriticalSection), 32, true);
      if (lock != 0) {
        CriticalSection* section = At<CriticalSection>(lock);
        section->event.type = kSynchronizationEvent;
        section->event.absolute = (10000 + 255) >> 8;
        section->lock_count = -1;
      }
      return lock;
    }
    default:
      return 0;
  }
}

// Points the image's variable slots at SBX's records; a variable SBX doesn't
// know gets the kernel's "not there" mark, and is logged.
bool BindVariables(Memory& memory, const launcher::ImageMap& map) {
  for (const launcher::ImageImport& import : map.imports) {
    if (import.thunk != 0) {
      continue;  // a function: the generated code calls SBX's or ReXGlue's answer by name
    }
    if (import.library != "xboxkrnl.exe") {
      SBX_LOG_ERROR("memory: a variable from {} (ordinal {}) isn't one SBX has", import.library,
                    import.ordinal());
      return false;
    }
    const uint32_t variable = MakeVariable(memory, import.ordinal(), map);
    if (variable == 0) {
      SBX_LOG_WARN("memory: the kernel variable {} isn't one SBX has", import.ordinal());
      *At<u32_be>(import.slot) = 0xD000BEEFu | uint32_t(import.ordinal() & 0xFFF) << 16;
      continue;
    }
    *At<u32_be>(import.slot) = variable;
  }
  return true;
}

// Needs: --sbx_memory with its groups (imports.cpp), the image map file.
bool Make(const std::filesystem::path& assets) {
  const std::filesystem::path path = assets / launcher::kImageMapFile;
  std::vector<uint8_t> data;
  launcher::ImageMap map;
  std::string error;
  if (!ReadFile(path, data)) {
    SBX_LOG_ERROR("memory: can't read {}", path.string());
    return false;
  }
  if (!launcher::ReadImageMap(data, map, error) ||
      !sbx::image_map::Fits(map, kImageBase, kImageSize, kCodeBase, kCodeSize, error)) {
    SBX_LOG_ERROR("memory: {}: {}", path.string(), error);
    return false;
  }
#ifdef SBX_OWN_MAIN
  // Nothing else knows the title's thread local slots without ReXGlue's
  // loader: a map made before the launcher wrote them is refused here.
  memory_link::ImageTls tls;
  if (!ImageTls(map, &tls)) {
    SBX_LOG_ERROR("memory: {} is from an older launcher (no thread local slots); install the "
                  "game again",
                  path.string());
    return false;
  }
#endif
  sbx::tables::ApplyTo(map, assets);  // the installed tables over the image
  SetHostProtection(SBX_GET(sbx_memory_host_protection));
  if (!MakeSbxMemory()) {
    return false;
  }
  Memory& memory = *SbxMemory();
  // From here every guest pointer SBX's code makes is into SBX's memory.
  guest::memory_base = memory.base();
  if (!MapImage(memory, map) || !FillFunctionTable(memory)) {
    return false;
  }
  g_records.thread_type = MakeObjectType(memory, FourCC('T', 'h', 'r', 'd'));
  g_records.event_type = MakeObjectType(memory, FourCC('E', 'v', 'n', 't'));
  g_records.timer_type = MakeObjectType(memory, FourCC('T', 'i', 'm', 'r'));
  if (g_records.thread_type == 0 || g_records.event_type == 0 || g_records.timer_type == 0 ||
      !MakeProcesses(memory, map) || !BindVariables(memory, map)) {
    return false;
  }
  ProtectImage(memory, map);
  g_records.stack_size = map.stack_size;
  g_records.entry_point = map.entry;
  SBX_LOG_INFO("memory: the title is in SBX's memory ({}, {} sections, entry 0x{:08X}, stack "
               "0x{:X})",
               path.string(), map.sections.size(), map.entry, map.stack_size);
  return true;
}

}  // namespace

bool Start(const std::filesystem::path& assets) {
  if (!MemoryWanted()) {
    return false;
  }
  if (!Make(assets)) {
    // Half-made memory can't be handed back: the game can't run on either.
    if (SbxMemory() != nullptr) {
      SBX_LOG_ERROR("memory: SBX's memory couldn't be finished; the game can't go on");
      std::abort();
    }
    SBX_LOG_ERROR("memory: the game stays on ReXGlue's memory (sbx_memory refused)");
    return false;
  }
  return true;
}

uint32_t TitleProcess() { return g_records.title_process; }
uint32_t SystemProcess() { return g_records.system_process; }
uint32_t ThreadObjectType() { return g_records.thread_type; }
uint32_t EventObjectType() { return g_records.event_type; }
uint32_t TimerObjectType() { return g_records.timer_type; }
uint32_t StackSize() { return g_records.stack_size; }
uint32_t EntryPoint() { return g_records.entry_point; }

PPCFunc* TableFunction(uint32_t address) {
  Memory* memory = SbxMemory();
  if (memory == nullptr || address - kCodeBase >= kCodeSize + kThunkReserve || address % 4 != 0) {
    return nullptr;
  }
  PPCFunc* function = nullptr;
  std::memcpy(&function, memory->Translate(kFunctionTable) + uint64_t(address - kCodeBase) * 2,
              sizeof(function));
  return function;
}

}  // namespace guest::kernel::title
