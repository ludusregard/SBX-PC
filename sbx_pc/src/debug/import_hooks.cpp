// The measure build's import hooks (CMake option SBX_MEASURE, --log_imports):
// each kernel and XAM import the generated code declares is defined here, so
// every caller, recompiled or ours, comes through this file first (a
// definition in the program wins over ReXGlue's library at link time). Each
// counts the call, notes its caller and runs ReXGlue's answer, found once by
// name in the loaded library. They're weak: the imports SBX answers itself
// (src/guest/kernel/) define their own hooks, which count the same way.

#ifdef SBX_MEASURE

#include "debug/measure.h"
#include "guest.h"

#define SBX_IMPORT(name)                                                          \
  extern "C" __attribute__((weak)) void __imp__##name(PPCContext& __restrict ctx, \
                                                     uint8_t* base) {             \
    static constinit ::measure::ImportEntry entry{#name};                         \
    ::measure::ImportCalled(entry, ctx)(ctx, base);                               \
  }

#include "debug/import_list.inc"

#undef SBX_IMPORT

#endif  // SBX_MEASURE
