// The race overlays' deleting destructors: the base overlay's and the
// smoke's.

#include "base/settings.h"
#include "game/memory.h"
#include "game/race_overlays.h"


namespace {

using game::Overlay;
using game::Smoke;
using guest::AddressOf;
using guest::At;
using guest::Guest;

void OperatorDelete(Guest& g, const void* block) { game::memory::OperatorDelete(g, block); }

}  // namespace

namespace game {

// Overlay's deleting destructor: the base vtable back, freed with flag 1.
uint32_t DeleteOverlay(Guest& g, Overlay* overlay, uint32_t flags) {
  overlay->vtable = Overlay::kVtable;
  if ((flags & 1) != 0) {
    OperatorDelete(g, overlay);
  }
  return AddressOf(overlay);
}

// Smoke's deleting destructor: Smoke::~Smoke (race_overlays.cpp's, no plain
// function declared), freed with flag 1.
uint32_t DeleteSmoke(Guest& g, Smoke* smoke, uint32_t flags) {
  game::SmokeDestruct(g, smoke);  // Smoke::~Smoke
  if ((flags & 1) != 0) {
    OperatorDelete(g, smoke);
  }
  return AddressOf(smoke);
}

}  // namespace game

#define SBX_OVERLAY_DELETE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// r3 the overlay, r4 the flags.
extern "C" GUEST_FUNC(sub_82126230) {
  SBX_OVERLAY_DELETE_FALLBACK(sub_82126230)
  ctx.r3.u64 = game::DeleteOverlay(g, At<Overlay>(ctx.r3.u32), ctx.r4.u32);
}
extern "C" GUEST_FUNC(sub_8212ADE8) {
  SBX_OVERLAY_DELETE_FALLBACK(sub_8212ADE8)
  ctx.r3.u64 = game::DeleteSmoke(g, At<Smoke>(ctx.r3.u32), ctx.r4.u32);
}
