// XAudio's small helpers in C++: vtable setup and teardown,
// reverb defaults, codec packet lists, allocation. The mixer and decoding stay recompiled.

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/memory.h"

namespace {

using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

// A voice's parts (and XAudio's objects) begin with one or two vtables.
struct VtablePair {
  u32_be first;
  u32_be second;
};

}  // namespace

#define SBX_XAUDIO_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();            \
  Guest g(ctx, base);

// --- Reached without XAudio started ---

namespace {

// XAudio's object base's vtable (slot 0 its deleting destructor), held by
// XAudio's two static lock owners (static_init.cpp) and the cars' reverb
// state (audio/voices/reverb.cpp).
constexpr uint32_t kObjectBaseVtable = 0x820476DC;
// The attributes XAudio allocates its objects with (XAudio::Free's).
constexpr uint32_t kObjectAttributes = 0x61820000;

// The objects the shared getter below reads (XAudio's and the game's): the
// word at +4.
struct WordAt4Object {
  u32_be unknown_0;
  u32_be word;
};
GUEST_OFFSET(WordAt4Object, word, 4);

// XAudio's object base's deleting destructor: the base's vtable put back, and
// the block freed (XAudio::Free, XMemFree with XAudio's attributes) when bit 0
// of `flags` asks.
void DestroyObjectBase(Guest& g, VtablePair* object, uint32_t flags) {
  object->first = kObjectBaseVtable;
  if ((flags & 1) != 0) {
    game::memory::FreeByAttributes(g, AddressOf(object), kObjectAttributes);  // XMemFree
  }
}

}  // namespace

// XAudioObject::DeletingDestructor: r4 the flags; returns the object.
extern "C" GUEST_FUNC(sub_82446F78) {
  SBX_XAUDIO_FALLBACK(sub_82446F78)
  VtablePair* object = At<VtablePair>(ctx.r3.u32);
  DestroyObjectBase(g, object, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(object);
}

// The word at +4: a getter XAudio shares with the game's classes (slot 17 of
// the camera effects' vtables among them).
extern "C" GUEST_FUNC(sub_82443A38) {
  SBX_XAUDIO_FALLBACK(sub_82443A38)
  ctx.r3.u64 = At<WordAt4Object>(ctx.r3.u32)->word;
}
