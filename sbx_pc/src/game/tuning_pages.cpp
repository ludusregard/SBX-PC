// Tuning pages (--native_tuning_pages): sticker movies and the vinyl page's busy icon.

#include "base/settings.h"
#include "game/guest_types.h"

SBX_SETTING_BOOL(native_tuning_pages, true, "Overrides", "Cars", "Tuning page sticker movies.");

namespace {

using guest::Guest;
using guest::u32_be;

// Each sticker's first texture is restored with kind 3, the next with kind 2.
constexpr uint32_t kStickerTextures[16] = {
    159, 161, 163, 165, 167, 169, 173, 176, 178, 180, 182, 190, 192, 194, 196, 198,
};
constexpr uint32_t kFirstTextureKind = 3;
constexpr uint32_t kSecondTextureKind = 2;

struct TuningScreen {
  uint8_t unknown_0[10016];
  u32_be busy_icon[5];  // The vinyl page's.
};

bool On() { return SBX_GET(native_tuning_pages); }

void RestoreMovieTexture(Guest& g, uint32_t images, uint32_t kind, uint32_t texture) {
  g.Call(sub_82205FA0, images, kind, texture);  // DecalImages::RestoreMovieTexture
}

}  // namespace

#define SBX_TUNING_PAGES_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                    \
  if (!On()) {                            \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  Guest g(ctx, base);

// DecalImages::RestoreStickerMovie
extern "C" REX_FUNC(sub_821F50F8) {
  SBX_TUNING_PAGES_FALLBACK(sub_821F50F8)
  const uint32_t images = ctx.r3.u32;
  for (uint32_t texture : kStickerTextures) {
    RestoreMovieTexture(g, images, kFirstTextureKind, texture);
  }
  for (uint32_t texture : kStickerTextures) {
    RestoreMovieTexture(g, images, kSecondTextureKind, texture + 1);
  }
}

// TuningScreen::SetUpVinylBusyIcon: returns r3 unchanged.
extern "C" REX_FUNC(sub_821FC6A0) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC6A0)
  TuningScreen* screen = guest::At<TuningScreen>(ctx.r3.u32);
  static constexpr uint32_t kBusyIcon[5] = {0, 13, 155, 154, 156};
  for (int i = 0; i < 5; i++) {
    screen->busy_icon[i] = kBusyIcon[i];
  }
}

// DecalImages::RestoreMovieTexture: the callees are still recompiled.
extern "C" REX_FUNC(sub_82205FA0) {
  SBX_TUNING_PAGES_FALLBACK(sub_82205FA0)
  const uint32_t images = ctx.r3.u32, kind = ctx.r4.u32, texture = ctx.r5.u32;
  g.Call(sub_82202780, images);
  g.Call(sub_821F6CD8, images, kind, texture);
}
