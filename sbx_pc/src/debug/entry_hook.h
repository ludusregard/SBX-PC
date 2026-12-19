// The measure build's entry hook (CMake option SBX_MEASURE): put before the
// generated code's own header (sbx_pch.h), whose DEFINE_REX_FUNC gives way to
// this one. Each generated function keeps its weak name for overrides and its
// __imp__ name for the original, and reports its calls to debug/measure.cpp
// before running its body (--log_recompiled, --log_originals).

#pragma once

#include "debug/measure.h"

#define DEFINE_REX_FUNC(name)                                                               \
  __attribute__((alias("__imp__" #name))) __attribute__((weak, noinline)) extern "C"       \
  REX_FUNC(name);                                                                           \
  static void sbx_measured_##name(PPCContext& __restrict ctx, uint8_t* base);               \
  extern "C" REX_FUNC(__imp__##name) {                                                      \
    static constinit ::measure::FunctionEntry sbx_entry{#name};                             \
    ::measure::Entered(sbx_entry, ctx, reinterpret_cast<const void*>(&__imp__##name));      \
    sbx_measured_##name(ctx, base);                                                         \
  }                                                                                         \
  static void sbx_measured_##name([[maybe_unused]] PPCContext& __restrict ctx, uint8_t* base)
