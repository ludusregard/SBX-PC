// What the generated code still asks of ReXGlue's runtime, answered by SBX in
// the build with SBX's own main() (CMake SBX_OWN_MAIN), where that runtime
// isn't made. Each definition here takes the place of the library's: a
// definition in the program wins over the one in ReXGlue's library at link
// time, as the kernel imports' do (guest/kernel/imports.h).
//
// - The processor's time base (mftb, and the game's QueryPerformanceCounter):
//   SBX's clock (guest/kernel/clock.h).
// - An indirect call to an address the function table has nothing for: logged
//   with the address and the function that made it, and stopped (the table,
//   title.cpp, holds every function).
// - The GPU's registers (0x7F000000-0x7FFFFFFF): ReXGlue's kernel had no GPU
//   to map there, so a store went nowhere and a load read an uninitialized
//   word; here a store goes nowhere and a load reads 0. The first access is
//   logged.
// - The imports nothing of SBX's answers: none is reached with the settings
//   this build forces on (main.cpp); a call logs its name and caller and
//   stops (ReXGlue's answer would find no kernel). KeEnableFpuExceptions is
//   answered as ReXGlue's was: nothing.

#include "base/log.h"
#include "guest.h"
#include "guest/kernel/clock.h"
#include "system/call_table.h"

#include <rex/chrono/clock.h>
#include <rex/ppc/func.h>
#include <rex/system/mmio_handler.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>

// --- The time base ---

uint64_t rex::chrono::Clock::QueryGuestTickCount() { return guest::kernel::clock::TimeBase(); }

// --- Indirect calls ---

namespace {

// The guest function whose code holds `host` (a return address): the one of
// the call table's functions (native, recompiled, the generated code's named
// ones) starting closest below it. 0 if none.
uint32_t CallerOf(const void* host) {
  const auto at = reinterpret_cast<uintptr_t>(host);
  uintptr_t best_start = 0;
  uint32_t best = 0;
  auto consider = [&](uint32_t address, PPCFunc* function) {
    const auto start = reinterpret_cast<uintptr_t>(function);
    if (function != nullptr && start <= at && start > best_start) {
      best_start = start;
      best = address;
    }
  };
  for (size_t i = 0; i < sbx::call_table::kEntryCount; ++i) {
    consider(sbx::call_table::kEntries[i].address, sbx::call_table::kEntries[i].function);
  }
  for (size_t i = 0; i < sbx::call_table::kOriginalCount; ++i) {
    consider(sbx::call_table::kOriginals[i].address, sbx::call_table::kOriginals[i].function);
  }
  for (size_t i = 0; i < sbx::call_table::kGeneratedNamedCount; ++i) {
    consider(sbx::call_table::kGeneratedNamed[i].address, sbx::call_table::kGeneratedNamed[i].function);
  }
  return best;
}

}  // namespace

PPCFunc* rex::runtime::ResolveIndirectFunction(uint32_t guest_address) {
  const sbx::call_table::Entry* entry = sbx::call_table::Find(guest_address);
  const uint32_t caller = CallerOf(__builtin_return_address(0));
  const sbx::call_table::Entry* from = caller != 0 ? sbx::call_table::Find(caller) : nullptr;
  SBX_LOG_ERROR("call to 0x{:08X} ({}) from sub_{:08X} ({}): no function there; the game can't go on",
                guest_address, entry != nullptr && entry->name[0] != '\0' ? entry->name : "no name",
                caller, from != nullptr && from->name[0] != '\0' ? from->name : "no name");
  std::abort();
}

// --- The GPU's registers ---

namespace {

// Stands for the handler the generated code asks for; its two checks below
// never read it.
alignas(rex::runtime::MMIOHandler) unsigned char gpu_registers[sizeof(rex::runtime::MMIOHandler)];

void NoteGpuRegisterAccess(uint32_t address, bool store) {
  static std::atomic<bool> noted{false};
  if (!noted.exchange(true)) {
    SBX_LOG_INFO("video: the game {} the GPU's register at 0x{:08X}: no GPU there (stores go "
                 "nowhere, loads read 0); later accesses aren't logged",
                 store ? "wrote" : "read", address);
  }
}

}  // namespace

rex::runtime::MMIOHandler* rex::runtime::MMIOHandler::global_handler() {
  return reinterpret_cast<MMIOHandler*>(gpu_registers);
}

bool rex::runtime::MMIOHandler::CheckLoad(uint32_t virtual_address, uint32_t* out_value) {
  NoteGpuRegisterAccess(virtual_address, false);
  *out_value = 0;
  return false;
}

bool rex::runtime::MMIOHandler::CheckStore(uint32_t virtual_address, uint32_t value) {
  (void)value;
  NoteGpuRegisterAccess(virtual_address, true);
  return false;
}

// --- Imports nothing of SBX's answers ---

#define SBX_STOPPED_IMPORT(name)                                                           \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t*) {                    \
    SBX_LOG_ERROR("kernel: " #name " called from 0x{:08X}: SBX doesn't answer it and "    \
                  "ReXGlue's kernel isn't made in this build; the game can't go on",       \
                  uint32_t(ctx.lr));                                                       \
    std::abort();                                                                          \
  }

extern "C" void __imp__KeEnableFpuExceptions(PPCContext&, uint8_t*) {}

SBX_STOPPED_IMPORT(NetDll_WSAGetLastError)
SBX_STOPPED_IMPORT(NetDll_WSAStartup)
SBX_STOPPED_IMPORT(NetDll_XNetGetTitleXnAddr)
SBX_STOPPED_IMPORT(NetDll_XNetXnAddrToInAddr)
SBX_STOPPED_IMPORT(NetDll_XNetXnAddrToMachineId)
SBX_STOPPED_IMPORT(NetDll___WSAFDIsSet)
SBX_STOPPED_IMPORT(NetDll_accept)
SBX_STOPPED_IMPORT(NetDll_bind)
SBX_STOPPED_IMPORT(NetDll_closesocket)
SBX_STOPPED_IMPORT(NetDll_connect)
SBX_STOPPED_IMPORT(NetDll_ioctlsocket)
SBX_STOPPED_IMPORT(NetDll_listen)
SBX_STOPPED_IMPORT(NetDll_recvfrom)
SBX_STOPPED_IMPORT(NetDll_select)
SBX_STOPPED_IMPORT(NetDll_sendto)
SBX_STOPPED_IMPORT(NetDll_socket)
SBX_STOPPED_IMPORT(RtlCaptureContext)
SBX_STOPPED_IMPORT(RtlUnwind)
SBX_STOPPED_IMPORT(XMACreateContext)
SBX_STOPPED_IMPORT(XMAReleaseContext)
SBX_STOPPED_IMPORT(XMsgInProcessCall)
SBX_STOPPED_IMPORT(XNotifyGetNext)
SBX_STOPPED_IMPORT(XamAlloc)
SBX_STOPPED_IMPORT(XamContentCreateEnumerator)
SBX_STOPPED_IMPORT(XamContentGetDeviceData)
SBX_STOPPED_IMPORT(XamFree)
SBX_STOPPED_IMPORT(XamGetExecutionId)
SBX_STOPPED_IMPORT(XamGetSystemVersion)
SBX_STOPPED_IMPORT(XamInputGetCapabilities)
SBX_STOPPED_IMPORT(XamInputGetState)
SBX_STOPPED_IMPORT(XamInputSetState)
SBX_STOPPED_IMPORT(XamLoaderLaunchTitle)
SBX_STOPPED_IMPORT(XamNotifyCreateListener)
SBX_STOPPED_IMPORT(XamSessionCreateHandle)
SBX_STOPPED_IMPORT(XamSessionRefObjByHandle)
SBX_STOPPED_IMPORT(XamShowDirtyDiscErrorUI)
SBX_STOPPED_IMPORT(XamShowFriendsUI)
SBX_STOPPED_IMPORT(XamShowGamerCardUIForXUID)
SBX_STOPPED_IMPORT(XamShowMessageBoxUIEx)
SBX_STOPPED_IMPORT(XamShowPlayerReviewUI)
SBX_STOPPED_IMPORT(XamShowSigninUI)
SBX_STOPPED_IMPORT(XamUserCheckPrivilege)
SBX_STOPPED_IMPORT(XamUserCreateStatsEnumerator)
SBX_STOPPED_IMPORT(XamUserGetName)
SBX_STOPPED_IMPORT(XamUserGetSigninState)
SBX_STOPPED_IMPORT(XamUserGetXUID)
SBX_STOPPED_IMPORT(XamVoiceClose)
SBX_STOPPED_IMPORT(XamVoiceCreate)
SBX_STOPPED_IMPORT(XamVoiceHeadsetPresent)
SBX_STOPPED_IMPORT(XamVoiceSubmitPacket)
SBX_STOPPED_IMPORT(XexCheckExecutablePrivilege)
SBX_STOPPED_IMPORT(XexGetModuleHandle)
SBX_STOPPED_IMPORT(XexGetProcedureAddress)
SBX_STOPPED_IMPORT(__C_specific_handler)
