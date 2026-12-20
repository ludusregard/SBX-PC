// Tuning pages: the decal images the vinyl and
// sticker editors draw, and the editors' movie textures.

#include "base/settings.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/car_makers.h"
#include "game/car_models.h"
#include "game/front_end_movies.h"
#include "game/memory.h"
#include "game/tuning_addons.h"
#include "game/tuning_pages.h"
#include "game/guest_types.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "renderer/buffers.h"
#include "renderer/device_resources.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;


constexpr int32_t kVinylMovie = 13;
constexpr int32_t kStickerMovie = 14;

// The archive's callback for a decal image's load (DecalImages::OnLoaded).
constexpr uint32_t kOnImageLoaded = 0x821FC748;

// The movie's texture slot's texture word.
u32_be& MovieTextureSlot(UiMovie* movie, uint32_t slot) {
  return At<MovieTexture>(*guest::Element<u32_be>(movie->textures.data, slot))->texture;
}

// Texture::Free: frees the texture whose header and data words these are.
void FreeTexture(Guest& g, u32_be* header, u32_be* data) { TextureFree(g, header, data); }

uint32_t AssetSize(Guest& g, uint32_t asset) {
  return ArchiveAssetSize(asset);  // Archive::AssetSize
}

// The images' asset ids by entry: the placeholders 161, 187 and 381 load
// their own assets in some ranges. False where the entry keeps its id.
bool ImageAsset(uint32_t entry, uint32_t id, uint32_t* asset) {
  const int32_t index = int32_t(entry);
  uint32_t placeholder;
  uint32_t replacement;
  if (entry <= 20) {
    placeholder = 161;
    replacement = 22600;
  } else if ((index >= 21 && index <= 41) || uint32_t(index - 42) <= 8) {
    placeholder = 187;
    replacement = 22601;
  } else if (uint32_t(index - 51) <= 28) {
    placeholder = 381;
    replacement = 22602;
  } else if (uint32_t(index - 80) <= 28) {
    placeholder = 381;
    replacement = 22603;
  } else {
    return false;
  }
  *asset = id == placeholder ? replacement : id;
  return true;
}

// The load of an entry's asset into its buffer.
void LoadImage(Guest& g, DecalImage* image) {
  // OnLoaded matches the handle; the state and loaded flag are set here after.
  game::ArchiveCallbackHold hold;
  image->handle = ArchiveLoad(g, uint32_t(image->asset), uint32_t(image->buffer), kOnImageLoaded,
                              AddressOf(image), 0u, 0u);  // Archive::Load
  image->state = DecalImage::kLoading;
  image->requested = 1;
  image->size = AssetSize(g, image->asset);
  image->loaded = 0;
}

// A buffer for the entry's asset, then its load.
void AllocateAndLoadImage(Guest& g, DecalImage* image) {
  constexpr uint32_t kMemCommit = 0x1000;
  constexpr uint32_t kPageReadWrite = 4;
  const uint32_t size = AssetSize(g, image->asset);
  image->buffer = memory::AllocateVirtual(g, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
  LoadImage(g, image);
}

}  // namespace

// Texture::FromTGA (sub_820ED160): a 32-bit texture from a TGA file, its
// rows copied into the texture's surface.
void TextureFromTGA(Guest& g, uint32_t file, uint32_t size, u32_be* header, u32_be* data) {
  constexpr uint32_t kFormat = 0x18280086;
  constexpr uint32_t kFileWord = 180;  // The caller's parameter word for r3.
  constexpr uint32_t kPixels = 80;
  constexpr uint32_t kLocked = 88;  // The locked rect (pitch first).
  constexpr uint32_t kTGAHeader = 96;
  guest::StackFrame frame(g.ctx, 160);
  *At<u32_be>(frame.Local(kFileWord)) = file;
  game::TgaClearHeader(At<TGAHeader>(frame.Local(kTGAHeader)));  // TGAHeader::Clear
  *At<u32_be>(frame.Local(kPixels)) = 0;
  game::TgaCreateImage(g, At<TGAHeader>(frame.Local(kTGAHeader)), size,
                       *At<u32_be>(frame.Local(kFileWord)), At<u32_be>(frame.Local(kPixels)));  // TGA::CreateImage
  const TGAHeader* tga = At<TGAHeader>(frame.Local(kTGAHeader));
  game::TextureCreate(g, kFormat, uint32_t(tga->width), uint32_t(tga->height), header,
                      data);  // Texture::Create
  const uint32_t surface =
      renderer::device::TextureSurfaceLevel(g, uint32_t(*header), 0u);  // Texture::GetSurfaceLevel
  renderer::device::LockSurfaceRect(g, At<renderer::device::SurfaceHeader>(surface),
                                    At<renderer::device::LockedRect>(frame.Local(kLocked)), 0u,
                                    0u);  // Surface::LockRect
  const uint32_t pitch = *At<u32_be>(frame.Local(kLocked));
  renderer::device::UnlockSurfaceRect(
      At<renderer::device::SurfaceHeader>(surface));  // Surface::UnlockRect
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(surface));  // Release
  uint32_t to = *data;
  uint32_t from = *At<u32_be>(frame.Local(kPixels));
  if (tga->height != 0) {
    for (int32_t row = 0; row < int32_t(uint32_t(tga->height)); row++) {
      renderer::Memcpy(g, to, from, uint32_t(tga->width) * 4);  // memcpy
      to += pitch & ~3u;
      from += uint32_t(tga->width) * 4;
    }
  }
  memory::FreeVirtual(g, uint32_t(*At<u32_be>(frame.Local(kPixels))), 0u, 0x8000u);  // VirtualFree
  game::crt::EmptyFunction();  // The header's destructor (does nothing)
}

// DecalImages::Load (sub_821F5060): entry `index` loads asset `asset`.
void DecalImagesLoad(Guest& g, DecalImages* images, uint32_t asset, int32_t index) {
  DecalImage* image = &images->images[index];
  image->asset = asset;
  AllocateAndLoadImage(g, image);
}

// DecalImages::Request (sub_821FC970): unless already loading or loaded.
void DecalImagesRequest(Guest& g, DecalImages* images, uint32_t id, uint32_t index) {
  DecalImage* image = guest::Element<DecalImage>(AddressOf(images->images), index);
  if (image->state == DecalImage::kLoading || image->state == DecalImage::kLoaded) {
    return;
  }
  uint32_t asset;
  if (ImageAsset(index, id, &asset)) {
    image->asset = asset;
  }
  AllocateAndLoadImage(g, image);
}

// DecalImages::Reload (sub_821FCAA0): another asset into the entry's buffer.
void DecalImagesReload(Guest& g, DecalImages* images, uint32_t id, uint32_t index) {
  DecalImage* image = guest::Element<DecalImage>(AddressOf(images->images), index);
  uint32_t asset;
  if (ImageAsset(index, id, &asset)) {
    image->asset = asset;
  }
  LoadImage(g, image);
}

// DecalImages::OnLoaded (sub_821FC748): the archive's callback.
void DecalImagesOnLoaded(uint32_t handle, DecalImage* image) {
  if (handle != image->handle) {
    return;
  }
  image->state = DecalImage::kLoaded;
  image->loaded = 1;
}

// DecalImages::AllLoaded (sub_821FC718)
bool DecalImagesAllLoaded(const DecalImages* images) {
  bool all = true;
  for (const DecalImage& image : images->images) {
    if (image.state == DecalImage::kLoading) {
      all = false;
    }
  }
  return all;
}

// DecalImages::Update (sub_821FC768): loaded images made textures.
void DecalImagesUpdate(Guest& g, DecalImages* images) {
  guest::StackFrame frame(g.ctx, 112);  // TextureFromTGA keeps its file word in this frame.
  for (DecalImage& image : images->images) {
    if (image.loaded != 0 && image.state == DecalImage::kLoaded) {
      TextureFromTGA(g, image.buffer, image.size, &image.texture_header, &image.texture_data);
      image.loaded = 0;
    }
  }
}

// DecalImages::FreeTexture (sub_821FC7E0): the entry's texture, unless a kept
// texture or (for the vinyl page's entries 33 to 50) another of them shows it.
void DecalImagesFreeTexture(Guest& g, DecalImages* images, int32_t index) {
  DecalImage* image = guest::Element<DecalImage>(AddressOf(images->images), uint32_t(index));
  const uint32_t header = image->texture_header;
  bool unused = true;
  for (const KeptTexture& kept : images->kept) {
    if (kept.header == header) {
      unused = false;
    }
  }
  if ((index >= 33 && index <= 41) || uint32_t(index - 42) <= 8) {
    for (int32_t other = 33; other <= 50; other++) {
      if (other != index && images->images[other].texture_header == header) {
        unused = false;
      }
    }
  }
  if (unused) {
    FreeTexture(g, &image->texture_header, &image->texture_data);
  }
}

// DecalImages::FreeKept (sub_821FC880): a kept texture no entry shows.
void DecalImagesFreeKept(Guest& g, DecalImages* images, int32_t index) {
  KeptTexture* kept = guest::Element<KeptTexture>(AddressOf(images->kept), uint32_t(index));
  for (const DecalImage& image : images->images) {
    if (image.texture_header == kept->header) {
      return;
    }
  }
  FreeTexture(g, &kept->header, &kept->data);
}

// DecalImages::SwapKept (sub_821FC8D8): an entry's texture and a kept one swapped.
void DecalImagesSwapKept(DecalImages* images, int32_t kept_index, int32_t index) {
  KeptTexture* kept = guest::Element<KeptTexture>(AddressOf(images->kept), uint32_t(kept_index));
  DecalImage* image = guest::Element<DecalImage>(AddressOf(images->images), uint32_t(index));
  const uint32_t header = image->texture_header;
  const uint32_t data = image->texture_data;
  image->texture_header = uint32_t(kept->header);
  image->texture_data = uint32_t(kept->data);
  kept->header = header;
  kept->data = data;
}

// DecalImages::Unload (sub_821FCBA8): a loaded entry's texture and buffer freed.
void DecalImagesUnload(Guest& g, DecalImages* images, int32_t index) {
  DecalImage* image = guest::Element<DecalImage>(AddressOf(images->images), uint32_t(index));
  if (image->state != DecalImage::kLoaded) {
    return;
  }
  image->asset = 0xFFFFFFFF;
  image->handle = 0;
  image->state = DecalImage::kNone;
  DecalImagesFreeTexture(g, images, index);
  image->texture_header = 0;
  image->texture_data = 0;
  memory::FreeVirtual(g, uint32_t(image->buffer), 0u, 0x8000u);  // VirtualFree
  image->buffer = 0;
  image->size = 0;
  image->loaded = 0;
  image->requested = 0;
}

// An index wrapped once into [0, count).
int32_t WrapOnce(int32_t index, int32_t count) {
  if (index < 0) {
    return index + count;
  }
  if (index >= count) {
    return index - count;
  }
  return index;
}

// DecalImages::LoadWindow (sub_821FCC30): `count` entries from `index` load
// the ids from `first` on, wrapping within kind 0's five (162 on), kind 1's
// 194 (188 on) or kind 2's 199 (382 on).
void DecalImagesLoadWindow(Guest& g, DecalImages* images, int32_t first, int32_t index,
                           int32_t count, uint32_t kind) {
  if (kind == 0) {
    for (int32_t i = 0; i < count; i++) {
      const int32_t id = WrapOnce(WrapOnce(first - 162 + i, 5), 5) + 162;
      DecalImagesReload(g, images, uint32_t(id), uint32_t(index + i));
    }
  } else if (kind == 1) {
    for (int32_t i = 0; i < count; i++) {
      DecalImagesReload(g, images, uint32_t(WrapOnce(first - 188 + i, 194) + 188),
                        uint32_t(index + i));
    }
  } else if (kind == 2) {
    for (int32_t i = 0; i < count; i++) {
      DecalImagesReload(g, images, uint32_t(WrapOnce(first - 382 + i, 199) + 382),
                        uint32_t(index + i));
    }
  }
}

// DecalImages::Scroll (sub_821FCE70): a window of entries moved one along
// (1 toward its start, 0 toward its end) and the freed end loads `id`.
void DecalImagesScroll(Guest& g, DecalImages* images, int32_t direction, int32_t first,
                       int32_t count, uint32_t id) {
  const int32_t last = first + count - 1;
  const uint32_t entries = AddressOf(images->images);
  const auto at = [&](int32_t i) { return guest::Element<DecalImage>(entries, uint32_t(i)); };
  if (direction == 1) {
    DecalImagesFreeTexture(g, images, first);
    for (int32_t i = first; i < last; i++) {
      at(i)->texture_data = uint32_t(at(i + 1)->texture_data);
      at(i)->texture_header = uint32_t(at(i + 1)->texture_header);
    }
    DecalImagesReload(g, images, id, uint32_t(last));
  } else if (direction == 0) {
    DecalImagesFreeTexture(g, images, last);
    for (int32_t i = last; i > first; i--) {
      at(i)->texture_data = uint32_t(at(i - 1)->texture_data);
      at(i)->texture_header = uint32_t(at(i - 1)->texture_header);
    }
    DecalImagesReload(g, images, id, uint32_t(first));
  }
}

// DecalImages::RestoreVinylTexture (sub_82202780): a movie 13 slot back to
// page 0's or 1's placeholder.
void RestoreVinylTexture(DecalImages* images, uint32_t page, uint32_t slot) {
  if (page > 1) {
    return;
  }
  MovieTextureSlot(FindMovie(kVinylMovie), slot) = uint32_t(images->vinyl_placeholders[page]);
}

// DecalImages::RestoreStickerTexture (sub_821F6CD8): a movie 14 slot back to
// kind 2's or 3's placeholder.
void RestoreStickerTexture(DecalImages* images, uint32_t kind, uint32_t slot) {
  if (kind != 2 && kind != 3) {
    return;
  }
  MovieTextureSlot(FindMovie(kStickerMovie), slot) =
      uint32_t(images->sticker_placeholders[kind - 2]);
}

// DecalImages::RestoreMovieTexture (sub_82205FA0)
void RestoreMovieTexture(DecalImages* images, uint32_t kind, uint32_t slot) {
  RestoreVinylTexture(images, kind, slot);
  RestoreStickerTexture(images, kind, slot);
}

// DecalImages::RestoreVinylMovie (sub_82205FD8): movie 13's slots back to
// their placeholders.
void RestoreVinylMovie(DecalImages* images) {
  static constexpr uint32_t kPage0Slots[] = {181, 183, 184, 191, 192, 193, 168, 169, 170, 171, 172, 173};
  static constexpr uint32_t kPage1Slots[] = {175, 177, 178, 194, 195, 196, 160, 161, 162, 163, 164, 165};
  for (uint32_t slot : kPage0Slots) {
    RestoreMovieTexture(images, 0, slot);
  }
  for (uint32_t slot : kPage1Slots) {
    RestoreMovieTexture(images, 1, slot);
  }
}

// DecalImages::RestoreStickerMovie (sub_821F50F8): movie 14's slots, each
// sticker's first with kind 3, the next with kind 2.
void RestoreStickerMovie(DecalImages* images) {
  static constexpr uint32_t kStickerTextures[16] = {
      159, 161, 163, 165, 167, 169, 173, 176, 178, 180, 182, 190, 192, 194, 196, 198,
  };
  for (uint32_t texture : kStickerTextures) {
    RestoreMovieTexture(images, 3, texture);
  }
  for (uint32_t texture : kStickerTextures) {
    RestoreMovieTexture(images, 2, texture + 1);
  }
}

// DecalImages::BindVinylTexture (sub_82202818): a page's entry shown in its
// movie 13 slot.
void BindVinylTexture(DecalImages* images, int32_t index, uint32_t page) {
  UiMovie* movie = FindMovie(kVinylMovie);
  int32_t slot = -1;
  if (page == 0) {
    if (index == 0) {
      slot = 181;
    } else if (index == 1) {
      slot = 183;
    } else if (index == 2) {
      slot = 184;
    } else if (index >= 6 && index <= 8) {
      slot = index + 185;
    } else if (index >= 14 && index <= 19) {
      slot = index + 154;
    }
  } else if (page == 1) {
    if (index == 21) {
      slot = 175;
    } else if (index == 22) {
      slot = 177;
    } else if (index == 23) {
      slot = 178;
    } else if (index >= 27 && index <= 29) {
      slot = index + 167;
    } else if (index >= 35 && index <= 40) {
      slot = index + 125;
    }
  }
  if (slot < 0) {
    return;
  }
  MovieTextureSlot(movie, uint32_t(slot)) = uint32_t(images->images[index].texture_header);
}

// DecalImages::SetSlot (sub_821F6B88): a sticker slot's two nodes and
// texture slots in movie 14: no entry shows the last entry's texture on the
// first node; otherwise `first` picks the node.
void DecalImagesSetSlot(Guest& g, DecalImages* images, int32_t scene, int32_t node_a,
                        int32_t node_b, uint32_t slot_a, uint32_t slot_b, int32_t index,
                        uint32_t first) {
  UiMovie* movie = FindMovie(kStickerMovie);
  const auto show = [&](int32_t node) {
    UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
  };
  const auto hide = [&](int32_t node) {
    UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
  };
  if (index < 0) {
    show(node_a);
    hide(node_b);
    MovieTextureSlot(movie, slot_a) =
        uint32_t(images->images[DecalImages::kImages - 1].texture_header);
    return;
  }
  uint32_t slot;
  if (first == 1) {
    show(node_a);
    hide(node_b);
    slot = slot_a;
  } else {
    hide(node_a);
    show(node_b);
    slot = slot_b;
  }
  MovieTextureSlot(movie, slot) =
      uint32_t(guest::Element<DecalImage>(AddressOf(images->images), uint32_t(index))->texture_header);
}

// DecalImages::UnloadAll (sub_82206538)
void DecalImagesUnloadAll(Guest& g, DecalImages* images) {
  RestoreVinylMovie(images);
  RestoreStickerMovie(images);
  for (int32_t i = 0; i < DecalImages::kImages; i++) {
    DecalImagesUnload(g, images, i);
  }
  for (KeptTexture& kept : images->kept) {
    if (kept.header != 0 && kept.data != 0) {
      FreeTexture(g, &kept.header, &kept.data);
    }
  }
}

}  // namespace game

using game::DecalImages;
using guest::At;
using guest::Guest;

#define SBX_TUNING_PAGES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// DecalImages:: functions: r3 the images.
#define SBX_DECAL_IMAGES(address, body)        \
  extern "C" GUEST_FUNC(sub_##address) {       \
    SBX_TUNING_PAGES_FALLBACK(sub_##address)   \
    DecalImages* images = At<DecalImages>(ctx.r3.u32); \
    body;                                      \
  }

SBX_DECAL_IMAGES(821F5060, game::DecalImagesLoad(g, images, ctx.r4.u32, ctx.r5.s32))  // Load: r4 asset, r5 entry
SBX_DECAL_IMAGES(821FC970, game::DecalImagesRequest(g, images, ctx.r4.u32, ctx.r5.u32))  // Request: r4 id, r5 entry
SBX_DECAL_IMAGES(821FCAA0, game::DecalImagesReload(g, images, ctx.r4.u32, ctx.r5.u32))  // Reload
SBX_DECAL_IMAGES(821FC768, game::DecalImagesUpdate(g, images))  // Update
SBX_DECAL_IMAGES(821FC7E0, game::DecalImagesFreeTexture(g, images, ctx.r4.s32))  // FreeTexture: r4 entry
SBX_DECAL_IMAGES(821FC880, game::DecalImagesFreeKept(g, images, ctx.r4.s32))  // FreeKept: r4 kept
SBX_DECAL_IMAGES(821FC8D8, game::DecalImagesSwapKept(images, ctx.r4.s32, ctx.r5.s32))  // SwapKept
SBX_DECAL_IMAGES(821FCBA8, game::DecalImagesUnload(g, images, ctx.r4.s32))  // Unload: r4 entry
SBX_DECAL_IMAGES(821FCC30, game::DecalImagesLoadWindow(g, images, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32))  // LoadWindow: r4 first id, r5 entry, r6 count, r7 kind
SBX_DECAL_IMAGES(821FCE70, game::DecalImagesScroll(g, images, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32))  // Scroll: r4 direction, r5 first entry, r6 count, r7 id
SBX_DECAL_IMAGES(82202780, game::RestoreVinylTexture(images, ctx.r4.u32, ctx.r5.u32))  // RestoreVinylTexture: r4 page, r5 slot
SBX_DECAL_IMAGES(821F6CD8, game::RestoreStickerTexture(images, ctx.r4.u32, ctx.r5.u32))  // RestoreStickerTexture: r4 kind, r5 slot
SBX_DECAL_IMAGES(82205FA0, game::RestoreMovieTexture(images, ctx.r4.u32, ctx.r5.u32))  // RestoreMovieTexture
SBX_DECAL_IMAGES(82205FD8, game::RestoreVinylMovie(images))  // RestoreVinylMovie
SBX_DECAL_IMAGES(821F50F8, game::RestoreStickerMovie(images))  // RestoreStickerMovie
SBX_DECAL_IMAGES(82202818, game::BindVinylTexture(images, ctx.r4.s32, ctx.r5.u32))  // BindVinylTexture: r4 entry, r5 page
SBX_DECAL_IMAGES(82206538, game::DecalImagesUnloadAll(g, images))  // UnloadAll
// SetSlot: r4 the scene, r5 and r6 the nodes, r7 and r8 the texture slots, r9 the entry, r10 first.
SBX_DECAL_IMAGES(821F6B88, game::DecalImagesSetSlot(g, images, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32, ctx.r8.u32, ctx.r9.s32, ctx.r10.u32))

// DecalImages::AllLoaded: 1 when no entry is loading.
extern "C" GUEST_FUNC(sub_821FC718) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC718)
  ctx.r3.u64 = game::DecalImagesAllLoaded(At<DecalImages>(ctx.r3.u32)) ? 1 : 0;
}

// DecalImages::OnLoaded: the archive's callback, r3 the load's handle, r6 the entry.
extern "C" GUEST_FUNC(sub_821FC748) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC748)
  game::DecalImagesOnLoaded(ctx.r3.u32, At<game::DecalImage>(ctx.r6.u32));
}

// Texture::FromTGA: r3 the file, r4 its size, r5 and r6 the texture's header and data words.
extern "C" GUEST_FUNC(sub_820ED160) {
  SBX_TUNING_PAGES_FALLBACK(sub_820ED160)
  game::TextureFromTGA(g, ctx.r3.u32, ctx.r4.u32, At<guest::u32_be>(ctx.r5.u32),
                       At<guest::u32_be>(ctx.r6.u32));
}

// TuningScreen::SetUpVinylBusyIcon: returns r3 unchanged.
extern "C" GUEST_FUNC(sub_821FC6A0) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC6A0)
  game::SetUpVinylBusyIcon(At<game::TuningScreen>(ctx.r3.u32));
}

// ---- The tuning screen's small helpers

namespace game {
namespace {

constexpr uint32_t kCategoryAero = 4;
constexpr uint32_t kCategoryExterior = 5;
constexpr uint32_t kCategoryInterior = 6;
constexpr uint32_t kItemVinyl = 6;  // Exterior's vinyl graphics.

bool OnVinylItem(const TuningScreen* screen) {
  return screen->category == kCategoryExterior && screen->item == kItemVinyl;
}

}  // namespace

// TuningScreen::PageCursor (sub_821CB270): the cursor of the page the state shows.
uint32_t TuningPageCursor(const TuningScreen* screen) {
  switch (uint32_t(screen->state - 3)) {
    case 0:
      return screen->category;
    case 1:
      return screen->item;
    case 2:
      return screen->level;
    case 3:
      return screen->type;
    case 4:
      return screen->bonnet_choice;
    case 5:
      return screen->option;
    case 6:
    case 8:
      return screen->dialog_cursor;
    default:
      return 0;
  }
}

// TuningScreen::PageItemCount (sub_821CB2E8): its rows.
uint32_t TuningPageItemCount(const TuningScreen* screen) {
  switch (uint32_t(screen->state - 3)) {
    case 0:
      return 7;
    case 1:
      return screen->item_count;
    case 2:
      return screen->level_count;
    case 3:
      return screen->type_count;
    case 4:
      return screen->row_count;
    case 5:
      return screen->option_count;
    case 6:
    case 8:
      return 2;
    case 7:
      return 1;
    default:
      return 0;
  }
}

namespace {

// TuningScreen::LevelCount (sub_821CAC60): the item's levels.
uint32_t StockLevelCount(const TuningScreen* screen) {
  const uint32_t item = screen->item;
  switch (uint32_t(screen->category)) {
    case 0:
      return item == 0 ? 10 : item <= 3 ? 7 : 0;
    case 1:
      return item <= 3 ? 7 : item == 4 ? 10 : 0;
    case 3:
      return item <= 2 ? 5 : 0;
    default:
      return 0;
  }
}

// TuningScreen::TypeCount (sub_821CACF0): the item's types.
uint32_t StockTypeCount(const TuningScreen* screen) {
  const uint32_t item = screen->item;
  switch (uint32_t(screen->category)) {
    case kCategoryAero:
      if (item == 3) {
        return screen->has_sixth_type != 0 ? 6 : 5;
      }
      if (item == 9) {
        return screen->has_third_type != 0 ? 3 : 2;
      }
      return item <= 4 ? 5 : item <= 8 ? 4 : 0;
    case kCategoryExterior:
      return item == 2 ? 3 : item == 3 ? 4 : 0;
    case kCategoryInterior:
      return item == 0 ? 5 : item == 1 ? 4 : item == 2 ? 6 : 0;
    default:
      return 0;
  }
}

}  // namespace

// The stock levels, then the item's addon parts (game/tuning_addons.h).
uint32_t TuningLevelCount(const TuningScreen* screen) {
  const uint32_t stock = StockLevelCount(screen);
  if (stock == 0 || !tuning_addons::KindOf(screen) || !launcher::parts::HasEffects(*tuning_addons::KindOf(screen))) {
    return stock;
  }
  return stock + uint32_t(tuning_addons::PartsOf(screen).size());
}

// The stock types, then the item's addon parts.
uint32_t TuningTypeCount(const TuningScreen* screen) {
  const uint32_t stock = StockTypeCount(screen);
  if (stock == 0 || !tuning_addons::KindOf(screen) || launcher::parts::HasEffects(*tuning_addons::KindOf(screen))) {
    return stock;
  }
  return stock + uint32_t(tuning_addons::PartsOf(screen).size());
}

// TuningScreen::IsSlotAvailable (sub_821CC6C0): an interior slot, checked
// only on the accessory's page in its slot mode.
uint32_t TuningSlotAvailable(const TuningScreen* screen, int32_t slot) {
  if (screen->category == kCategoryInterior && screen->item == 3 &&
      screen->interior_3_mode == 1) {
    return *guest::Element<u32_be>(AddressOf(screen->slot_available), uint32_t(slot));
  }
  return 1;
}

// The piece of TuningScreen::TestAndSetWheelFlag at sub_821CBC00: the type's flag set
// (aero item 0's owned table, indexed by the type).
void SetTypeFlag(TuningScreen* screen) {
  *guest::Element<i32_be>(AddressOf(screen->parts.aero[0].owned), screen->type) = 1;
}

// TuningScreen::SetWheelListEnd (sub_821E6170): the brand's list's last index.
// The stock models are SBX's WheelBrands table's (game/tuning_data.h), then
// the brand's addon wheels; an addon brand's are its wheels.
void SetWheelListEnd(TuningScreen* screen) {
  const uint32_t brand = screen->wheel_brand;
  if (brand < tuning_addons::BrandCount()) {
    screen->wheel_last_model = tuning_addons::StockModels(brand) - 1 + tuning_addons::AddonWheelCount(brand);
  }
}

// The vinyl images' groups: the first image of each.
constexpr int32_t kImageGroupStart[12] = {0, 43, 78, 106, 114, 142, 156, 165, 175, 180, 187, 192};

// TuningScreen::SetGroupImage (sub_821FB700): the group's first image picked.
void SetGroupImage(TuningScreen* screen, uint32_t group) {
  if (group <= 11) {
    screen->picked_image = uint32_t(kImageGroupStart[group]);
  }
}

// TuningScreen::SetImageGroup (sub_821FB798): the image's group.
void SetImageGroup(TuningScreen* screen, int32_t image) {
  uint32_t group = 0;
  while (group < 11 && image >= kImageGroupStart[group + 1]) {
    group++;
  }
  screen->image_group = group;
}

// TuningScreen::BeginLayerOrder and EndLayerOrder (sub_821FC4B0,
// sub_821FC508): the page's layer ids into the order page's work list and
// back.
void BeginLayerOrder(TuningScreen* screen) {
  if (!OnVinylItem(screen)) {
    return;
  }
  for (uint32_t k = 0; k < 3; k++) {
    const i32_be& id =
        *guest::Element<i32_be>(AddressOf(screen->saved_vinyl_ids), screen->editor_page * 3 + k);
    screen->layer_order_indices[k] = k;
    screen->layer_order[k] = int32_t(id);
  }
}

void EndLayerOrder(TuningScreen* screen) {
  if (!OnVinylItem(screen)) {
    return;
  }
  for (uint32_t k = 0; k < 3; k++) {
    *guest::Element<i32_be>(AddressOf(screen->saved_vinyl_ids), screen->editor_page * 3 + k) =
        int32_t(screen->layer_order[k]);
    screen->layer_order_indices[k] = k;
  }
}

// TuningScreen::SetEditorLimits (sub_821FC560): the vinyl editor's last
// page, layer and image (the sticker editor's otherwise).
void SetEditorLimits(TuningScreen* screen) {
  if (!OnVinylItem(screen)) {
    screen->editor_last_layer = 4;
    screen->editor_last_page = 5;
    screen->unknown_30792 = 4;
    screen->last_image = 198;
    return;
  }
  screen->editor_last_layer = 2;
  screen->editor_last_page = 1;
  screen->unknown_30792 = 2;
  if (screen->editor_page == 0) {
    screen->last_image = 4;
  } else if (screen->editor_page == 1) {
    screen->last_image = 193;
  }
}

// TuningScreen::SetLastImage (sub_821FC5D8)
void SetLastImage(TuningScreen* screen) {
  if (!OnVinylItem(screen)) {
    screen->last_image = 198;
  } else if (screen->editor_page == 0) {
    screen->last_image = 4;
  } else if (screen->editor_page == 1) {
    screen->last_image = 193;
  }
}

// TuningScreen::SetUpVinylBusyIcon (sub_821FC6A0): the busy icon in movie 13.
void SetUpVinylBusyIcon(TuningScreen* screen) {
  static constexpr uint32_t kBusyIcon[5] = {0, 13, 155, 154, 156};
  for (int i = 0; i < 5; i++) {
    screen->busy_icon[i] = kBusyIcon[i];
  }
}

// TuningScreen::KeepListTextures (sub_821FC918): on the vinyl item, the
// image list's nine textures (entries 12 to 20) kept in kept 6 to 14.
void KeepListTextures(TuningScreen* screen) {
  if (!OnVinylItem(screen)) {
    return;
  }
  DecalImages& images = screen->decal_images;
  for (int k = 0; k < 9; k++) {
    images.kept[6 + k].header = uint32_t(images.images[12 + k].texture_header);
    images.kept[6 + k].data = uint32_t(images.images[12 + k].texture_data);
  }
}

}  // namespace game

using game::TuningScreen;

// TuningScreen helpers: r3 the screen.
#define SBX_TUNING_SCREEN_HELPER(address, body)  \
  extern "C" GUEST_FUNC(sub_##address) {         \
    SBX_TUNING_PAGES_FALLBACK(sub_##address)     \
    [[maybe_unused]] TuningScreen* screen = At<TuningScreen>(ctx.r3.u32); \
    body;                                        \
  }

SBX_TUNING_SCREEN_HELPER(821CB270, ctx.r3.u64 = game::TuningPageCursor(screen))  // PageCursor
SBX_TUNING_SCREEN_HELPER(821CB2A8, ctx.r3.u64 = uint32_t(screen->category))  // PageCursor's state 3
SBX_TUNING_SCREEN_HELPER(821CB2E8, ctx.r3.u64 = game::TuningPageItemCount(screen))  // PageItemCount
SBX_TUNING_SCREEN_HELPER(821CB320, ctx.r3.u64 = 7)  // PageItemCount's state 3
SBX_TUNING_SCREEN_HELPER(821CAC60, ctx.r3.u64 = game::TuningLevelCount(screen))  // LevelCount
SBX_TUNING_SCREEN_HELPER(821CACF0, ctx.r3.u64 = game::TuningTypeCount(screen))  // TypeCount
SBX_TUNING_SCREEN_HELPER(821CC6C0, ctx.r3.u64 = game::TuningSlotAvailable(screen, ctx.r4.s32))  // IsSlotAvailable: r4 the slot
SBX_TUNING_SCREEN_HELPER(821CBC00, game::SetTypeFlag(screen))
SBX_TUNING_SCREEN_HELPER(821E6170, game::SetWheelListEnd(screen))  // SetWheelListEnd
SBX_TUNING_SCREEN_HELPER(821E61A4, screen->wheel_last_model = 0)  // SetWheelListEnd's brands 0, 7 and 13
SBX_TUNING_SCREEN_HELPER(821FB700, game::SetGroupImage(screen, ctx.r4.u32))  // SetGroupImage: r4 the group
SBX_TUNING_SCREEN_HELPER(821FB730, screen->picked_image = 0)  // SetGroupImage's group 0
SBX_TUNING_SCREEN_HELPER(821FB798, game::SetImageGroup(screen, ctx.r4.s32))  // SetImageGroup: r4 the image
SBX_TUNING_SCREEN_HELPER(821FC4B0, game::BeginLayerOrder(screen))  // BeginLayerOrder
SBX_TUNING_SCREEN_HELPER(821FC508, game::EndLayerOrder(screen))  // EndLayerOrder
SBX_TUNING_SCREEN_HELPER(821FC560, game::SetEditorLimits(screen))  // SetEditorLimits
SBX_TUNING_SCREEN_HELPER(821FC5D8, game::SetLastImage(screen))  // SetLastImage
SBX_TUNING_SCREEN_HELPER(821FC918, game::KeepListTextures(screen))  // KeepListTextures
SBX_TUNING_SCREEN_HELPER(821ED64C, ctx.r3.u64 = 3)  // A piece of InputInches answering 3

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_821FC878) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC878)
  (void)g;
}
extern "C" GUEST_FUNC(sub_821FC8D4) {
  SBX_TUNING_PAGES_FALLBACK(sub_821FC8D4)
  (void)g;
}
