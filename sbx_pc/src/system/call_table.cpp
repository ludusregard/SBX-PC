// SBX's call table (see call_table.h) and the guest's calls by address.

#include "system/call_table.h"

#include "base/log.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>

namespace sbx::call_table {
namespace {

constexpr uint32_t kCodeBase = uint32_t(GUEST_CODE_BASE);
constexpr uint32_t kCodeSize = uint32_t(GUEST_CODE_SIZE);

// One function pointer per 4 bytes of code, made from kEntries at the first
// call by address (11 MB of host memory).
PPCFunc** Lookup() {
  static std::once_flag once;
  static std::unique_ptr<PPCFunc*[]> table;
  std::call_once(once, [] {
    table = std::make_unique<PPCFunc*[]>(kCodeSize / 4 + 1);
    for (size_t i = 0; i < kEntryCount; ++i) {
      const uint32_t at = kEntries[i].address - kCodeBase;
      if (at < kCodeSize) {
        table[at / 4] = kEntries[i].function;
      }
    }
  });
  return table.get();
}

const char* NameOf(uint32_t address) {
  const Entry* entry = Find(address);
  return entry != nullptr && entry->name[0] != '\0' ? entry->name : "no name";
}

}  // namespace

const Entry* Find(uint32_t address) {
  const Entry* end = kEntries + kEntryCount;
  const Entry* it = std::lower_bound(kEntries, end, address,
                                     [](const Entry& e, uint32_t a) { return e.address < a; });
  return it != end && it->address == address ? it : nullptr;
}

}  // namespace sbx::call_table

namespace guest {

Function* FindFunction(uint32_t address) {
  const uint32_t at = address - uint32_t(GUEST_CODE_BASE);
  if (at >= uint32_t(GUEST_CODE_SIZE) || at % 4 != 0) {
    return nullptr;
  }
  return sbx::call_table::Lookup()[at / 4];
}

void CallIndirect(Context& ctx, uint8_t* base, uint32_t address) {
  if (Function* function = FindFunction(address)) {
    function(ctx, base);
    return;
  }
  SBX_LOG_ERROR("call to 0x{:08X} ({}) from 0x{:08X}: no native function; the game can't go on",
                address, sbx::call_table::NameOf(address), uint32_t(ctx.lr));
  std::abort();
}

uint32_t NoNativeFunction(Context& ctx, std::string_view function) {
  SBX_LOG_ERROR("{} called from 0x{:08X} (r3 {:08X}, r4 {:08X}, r5 {:08X}): its recompiled original "
                "isn't in SBX PC and nothing native covers this case; the game can't go on",
                function, uint32_t(ctx.lr), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  std::abort();
}

void Trap(Context& ctx, uint8_t* base, uint32_t type) {
  switch (type) {
    case 20:
    case 26:
      SBX_LOG_DEBUG("guest: service trap: {}",
                    std::string_view(reinterpret_cast<const char*>(GUEST_RAW_ADDR(ctx.r3.u32)), ctx.r4.u16));
      break;
    case 25:
      break;
    default:
      SBX_LOG_WARN("guest: trap (type {}) from 0x{:08X}", type, uint32_t(ctx.lr));
      break;
  }
}

}  // namespace guest
