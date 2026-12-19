// SBX's call table (see call_table.h).

#include "system/call_table.h"

#include "base/log.h"
#include "base/settings.h"

#include <rex/image_info.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <format>
#include <functional>
#include <string>

SBX_SETTING_BOOL(check_call_table, false, "Overrides", "System",
                 "Checks SBX's call table against the SDK's function table at start-up and logs "
                 "every difference",
                 sbx::kRestart);

extern const rex::PPCImageInfo PPCImageConfig;

namespace sbx::call_table {
namespace {

// The most differences of one kind written out; the rest are counted.
constexpr size_t kMaxListed = 32;

std::string Describe(uint32_t address, const char* name) {
  return name != nullptr && name[0] != '\0' ? std::format("{:08X} ({})", address, name)
                                            : std::format("{:08X}", address);
}

// The function the game's indirect calls (g.CallAddress, g.CallVirtual and the
// recompiled code's) reach for `address`: the slot in the SDK's table after the
// image (REX_LOOKUP_FUNC), else the SDK's dispatcher, which answers an address
// it has nothing for with its trap.
PPCFunc* SdkFunction(const uint8_t* membase, uint32_t address) {
  const rex::PPCImageInfo& image = PPCImageConfig;
  if (address - uint32_t(image.code_base) < uint32_t(image.code_size)) {
    const uint64_t slot = image.image_base + image.image_size + uint64_t(address - image.code_base) * 2;
    PPCFunc* function = *reinterpret_cast<PPCFunc* const*>(membase + slot);
    if (function != nullptr) {
      return function;
    }
  }
  return rex::runtime::ResolveIndirectFunction(address);
}

}  // namespace

const Entry* Find(uint32_t address) {
  const Entry* end = kEntries + kEntryCount;
  const Entry* it = std::lower_bound(kEntries, end, address,
                                     [](const Entry& e, uint32_t a) { return e.address < a; });
  return it != end && it->address == address ? it : nullptr;
}

CheckResult Check(const std::function<PPCFunc*(uint32_t)>& dispatch, PPCFunc* trap) {
  CheckResult r;

  // The table is sorted and has one entry an address.
  for (size_t i = 1; i < kEntryCount; ++i) {
    if (kEntries[i - 1].address >= kEntries[i].address && r.unsorted++ < kMaxListed) {
      SBX_LOG_ERROR("call table: {:08X} out of order or twice", kEntries[i].address);
    }
  }

  // Each entry's function is the one dispatched to for its address.
  for (size_t i = 0; i < kEntryCount; ++i) {
    const Entry& entry = kEntries[i];
    PPCFunc* function = dispatch(entry.address);
    if (function == entry.function) {
      ++r.same;
    } else if (function == trap) {
      if (r.missing++ < kMaxListed) {
        SBX_LOG_ERROR("call table: {}: not in the SDK's function table", Describe(entry.address, entry.name));
      }
    } else if (r.other++ < kMaxListed) {
      SBX_LOG_ERROR("call table: {}: the SDK's function table has another function",
                    Describe(entry.address, entry.name));
    }
  }

  // Every address dispatched to SBX's code is in the table, and every entry
  // really replaced its original. An address is overridden when the function
  // dispatched to isn't the recompiled original: the original's weak name is
  // an alias of it, so without an override the two are the same.
  for (size_t i = 0; i < kOriginalCount; ++i) {
    const Original& original = kOriginals[i];
    const bool overridden = dispatch(original.address) != original.function;
    const Entry* entry = Find(original.address);
    if (overridden && entry == nullptr) {
      if (r.not_listed++ < kMaxListed) {
        SBX_LOG_ERROR("call table: {:08X}: the SDK runs another function than the recompiled one, and the "
                      "table has none",
                      original.address);
      }
    } else if (!overridden && entry != nullptr) {
      if (r.not_linked++ < kMaxListed) {
        SBX_LOG_ERROR("call table: {}: the SDK still runs the recompiled function (SBX's isn't linked)",
                      Describe(original.address, entry->name));
      }
    }
  }
  // A build whose linker gives the weak names their own address (macOS) makes
  // every recompiled function look overridden.
  if (r.not_listed > kOriginalCount / 2) {
    SBX_LOG_WARN("call table: the recompiled functions' names aren't aliases of their originals in this "
                 "build, so which addresses are native couldn't be told ({} looked native without an entry)",
                 r.not_listed);
    r.not_listed = 0;
    r.aliases_unknown = true;
  }
  return r;
}

void CheckAgainstSdk() {
  if (!SBX_GET(check_call_table)) {
    return;
  }
  SBX_LOG_INFO("call table: {} native functions, {} recompiled", kEntryCount, kOriginalCount);
  // The SDK answers an address it has nothing for with its trap (0 is never
  // code).
  const uint8_t* membase = rex::Runtime::instance()->memory()->virtual_membase();
  const CheckResult r = Check([membase](uint32_t address) { return SdkFunction(membase, address); },
                              rex::runtime::ResolveIndirectFunction(0));
  if (r.clean()) {
    SBX_LOG_INFO("call table: all {} entries match the SDK's function table", r.same);
  } else {
    SBX_LOG_ERROR("call table: {} match; {} out of order, {} another function, {} not in the SDK's table, "
                  "{} native without an entry, {} not linked",
                  r.same, r.unsorted, r.other, r.missing, r.not_listed, r.not_linked);
  }
}

}  // namespace sbx::call_table
