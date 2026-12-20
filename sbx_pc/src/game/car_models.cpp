// Native car model loads: load slots, the car model's
// sets, decals and release, vinyl sheet textures, interior, cockpit and wheel
// loads, and the TGA reader for decals.
//
// Vinyl::Compress's encoder is the host's (vinyl_sheet.cpp), which also draws
// each decal into the sheet's host copy at sheet_resolution.

#include "game/car_models.h"
#include "game/car_registry.h"
#include "game/c_runtime.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/load_poll.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/model_animation.h"
#include "game/part_catalog.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/scene_models.h"
#include "game/std_types.h"
#include "game/table_refs.h"
#include "game/threads.h"
#include "game/vinyl_sheet.h"
#include "game/xapi.h"
#include "hooks/cut_car_wheels.h"
#include "hooks/parking_area_wheels.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/device_resources.h"
#include "renderer/resource_hooks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cstring>
#include <utility>
#include <vector>

namespace {
using game::TextureFree;

using game::AssetRecord;
using game::CarBodyLoads;
using game::CarModel;
using game::CarSceneRecord;
using game::CarScene;
using game::CockpitObject;
using game::DecalSlot;
using game::DeferredRelease;
using game::InteriorAccessoryLoad;
using game::InteriorObject;
using game::LoadSlot;
using game::PlateWords;
using game::RecordLayer;
using game::ScenePoolSet;
using game::TexturePair;
using game::TGAHeader;
using game::TGAImage;
using game::TGAReader;
using game::Wheels;
using game::XPR;
using guest::AddressOf;
using guest::be;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.

// Vinyl sheet size and the corner cleared before compression (writable).
struct SheetSize {
  u32_be width;
  u32_be height;
  u32_be corner_width;
  u32_be corner_height;
};
constexpr uint32_t kSheetSize = 0x825F2520;

SheetSize& Sheet() { return *At<SheetSize>(kSheetSize); }

constexpr uint32_t kEmptyText = 0x820021B0;  // "".
constexpr uint32_t kTgaTypeError = 0x8200668C;  // Debug text for an unsupported type.

// A8R8G8B8.
constexpr uint32_t kSheetFormat = 0x18280086;

// Archive::Load callbacks.
constexpr uint32_t kOnFileLoaded = 0x820D4448;       // CarModel::OnFileLoaded (set a).
constexpr uint32_t kOnFileLoadedB = 0x820D4C28;      // CarModel::OnFileLoadedB (set b).
constexpr uint32_t kOnDecalLoaded = 0x820D53F8;      // CarModel::OnDecalLoaded.
constexpr uint32_t kOnCockpitLoaded = 0x820D61D0;    // The cockpit's loads.
constexpr uint32_t kOnInteriorPartLoaded = 0x820D7228;
constexpr uint32_t kOnWheelPartLoaded = 0x820D89E8;

// Asset ids: each set's files are a block of ids per car.
constexpr uint32_t kSetANodeFile = 892, kSetABody = 890, kSetAStride = 226;
constexpr uint32_t kSetBNodeFile = 11062, kSetBBody = 11060, kSetBStride = 197;
constexpr uint32_t kSetCNodeFile = 19927, kSetCBody = 19925, kSetCStride = 55;
constexpr uint32_t kVinylLayers = 162;       // + the layer's index, layers 0-2;
constexpr uint32_t kVinylLayersHigh = 188;   // layers 3-5.
constexpr uint32_t kStickers = 382;          // + the sticker's index, unless a team emblem.
constexpr uint32_t kTire = 581, kAftermarketTire = 583, kCaliper = 886;

// A sticker record of this kind names its own asset id.
constexpr uint32_t kEmblemKind = 9;

uint32_t Memcpy(Guest& g, uint32_t to, uint32_t from, uint32_t bytes) {
  return renderer::Memcpy(g, to, from, bytes);
}
void Memset(Guest& g, uint32_t to, uint32_t value, uint32_t bytes) {
  game::crt::FillMemory(to, value, bytes);
}

constexpr uint32_t kMemCommit = 0x1000, kPageReadWrite = 4, kMemRelease = 0x8000;
uint32_t VirtualAlloc(Guest& g, uint32_t bytes) {
  return game::memory::AllocateVirtual(g, 0u, bytes, kMemCommit, kPageReadWrite);
}
uint32_t VirtualFree(Guest& g, uint32_t address) {
  return game::memory::FreeVirtual(g, address, 0u, kMemRelease);
}

uint32_t FreePagesAt(Guest& g, const u32_be* where) { return VirtualFree(g, *where); }

uint32_t AssetSize(Guest& g, uint32_t id) { return game::ArchiveAssetSize(id); }

// Archive::Load: returns the request's serial.
int32_t ArchiveLoad(Guest& g, uint32_t id, uint32_t destination, uint32_t callback,
                    uint32_t context) {
  return game::ArchiveLoad(g, id, destination, callback, context, 0u, 0u);
}

CarScene& SceneLoads() { return *At<CarScene>(*At<u32_be>(kCarScene)); }

// --- Load slots ---

// LoadSlot::Reset
void ResetSlot(LoadSlot* slot) {
  slot->unknown_0 = 0;   // The asset id.
  slot->unknown_4 = -1;  // The request.
  slot->unknown_8 = 0;   // The size.
  slot->block = 0;
  slot->keeps_block = 0;
  slot->state = 0;
}

constexpr uint32_t kSlotEmpty = 1, kSlotLoading = 2;

// The load sites below write a slot's request and state after Archive::Load,
// as the game does; each holds the callbacks until then (ArchiveCallbackHold).

// LoadSlot::LoadShared: loads into the car scene's shared load buffer.
uint32_t LoadShared(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context,
                    uint32_t callback) {
  game::ArchiveCallbackHold hold;
  const uint32_t buffer = SceneLoads().load_buffer;
  const uint32_t buffer_size = SceneLoads().load_buffer_size;
  slot->unknown_0 = id;
  const uint32_t size = AssetSize(g, id);
  slot->unknown_8 = size;
  if (size == 0 || buffer_size <= size) {
    slot->state = kSlotEmpty;
    return 0;
  }
  slot->block = buffer;
  slot->unknown_4 = ArchiveLoad(g, slot->unknown_0, buffer, callback, context);
  slot->state = kSlotLoading;
  slot->keeps_block = 1;
  return 1;
}

// LoadSlot::Load: loads into pages allocated for it.
uint32_t LoadAllocated(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context,
                       uint32_t callback) {
  game::ArchiveCallbackHold hold;
  slot->unknown_0 = id;
  const uint32_t size = AssetSize(g, id);
  slot->unknown_8 = size;
  if (size == 0) {
    slot->state = kSlotEmpty;
    return 0;
  }
  slot->block = VirtualAlloc(g, size);
  if (slot->block == 0) {
    game::threads::LastError(g);  // GetLastError (its answer isn't used)
  }
  slot->unknown_4 = ArchiveLoad(g, slot->unknown_0, slot->block, callback, context);
  slot->state = kSlotLoading;
  return 1;
}

// LoadSlot::ReleaseBuffer: a shared buffer is only let go. Returns the
// original's r3.
uint32_t ReleaseBuffer(Guest& g, LoadSlot* slot) {
  uint32_t result = AddressOf(slot);
  if (slot->keeps_block == 0) {
    result = slot->block;
    if (slot->block != 0) {
      result = VirtualFree(g, slot->block);
      slot->block = 0;
    }
  }
  if (slot->keeps_block != 0) {
    slot->block = 0;
  }
  return result;
}

// DeferRelease (sub_820C3D60): state 2 means to be released.
void QueueRelease(ScenePoolSet* set, const TexturePair& textures) {
  const int32_t count = int32_t(uint32_t(set->traffic_cars + set->car_models) << 2);
  for (int32_t i = 0; i < count; i++) {
    DeferredRelease& record = set->releases.get()[i];
    if (record.state != 0) {
      continue;
    }
    record.words[0] = textures.header;
    record.words[1] = textures.data;
    record.words[2] = textures.header_b;
    record.words[3] = textures.data_b;
    record.state = 2;
    return;
  }
}

// --- Textures ---

// Texture::Create: one level; header is VirtualAlloc'd, data is physical.
void CreateTexture(Guest& g, uint32_t format, uint32_t width, uint32_t height, u32_be* header_out,
                   u32_be* data_out) {
  constexpr uint32_t kHeaderBytes = 52;
  guest::StackFrame frame(g.ctx, 160);
  *header_out = VirtualAlloc(g, kHeaderBytes);
  Memset(g, *header_out, 0, kHeaderBytes);
  constexpr uint32_t kLevels = 1, kUsage = 2;
  const uint32_t size = renderer::device::SetTextureHeader(
      g, width, height, kLevels, kUsage, format, 0u, 0u, 0u, 0u, *header_out, 0u, 0u);
  constexpr uint32_t kWriteCombine = 0x404;  // PAGE_READWRITE | PAGE_WRITECOMBINE.
  *data_out = game::memory::AllocatePhysical(g, size, -1, 0u, kWriteCombine);  // XPhysicalAlloc
  Memset(g, *data_out, 0, size);
  game::RelocateResource(g, At<game::GpuResource>(uint32_t(*header_out)), uint32_t(*data_out));  // Resource::Relocate
}

void CreateSheet(Guest& g, CarModel* model) {
  CreateTexture(g, kSheetFormat, Sheet().width, Sheet().height, &model->loads.sheet.header,
                &model->loads.sheet.data);
  game::vinyl_sheet::Forget(model->loads.sheet.data);  // a host copy left at its address
}

// --- The car model ---

// The team emblem's asset id for the car's block (18 to 44), or -1.
int32_t TeamEmblem(int32_t block) {
  static constexpr int32_t kEmblems[27] = {
      178, -1,  -1,  -1,  -1,  -1,  167, 168, -1,  169, 170, 171, 172, 173,
      174, 175, 176, 177, 183, 184, 185, 186, 187, 179, 180, 181, 182};
  const uint32_t index = uint32_t(block - 18);
  return index < 27 ? kEmblems[index] : -1;
}

// Sticker group 7's first record becomes the team emblem (an addon car's
// base block's).
void SetTeamEmblem(CarModel* model) {
  const int32_t block = int32_t(game::ModelAssetBlock(uint32_t(model->record.unknown_0)));
  if (block < 18) {
    return;
  }
  const int32_t emblem = TeamEmblem(block);
  if (emblem == -1) {
    return;
  }
  RecordLayer& first = model->record.layers[6];
  first.unknown_0 = emblem;
  first.kind = kEmblemKind;
}

// Sticker groups in slot order; group n is the record's layers 6n to 6n+5.
constexpr int kStickerGroups[8] = {3, 2, 4, 5, 8, 7, 6, 1};

// CarModel::LoadDecals: stickers load last-first. OnDecalLoaded waits for all
// of them and sets the decals' state 3, so none may arrive before the state
// is set to 2.
void LoadDecals(Guest& g, CarModel* model) {
  game::ArchiveCallbackHold hold;
  const uint32_t context = AddressOf(model);
  bool asked = false;
  for (int i = 0; i < CarBodyLoads::kLayers; i++) {
    LoadSlot* slot = &model->loads.layers[i].load;
    const int32_t index = model->record.layers[i].unknown_0;
    if (index < 0) {
      slot->state = kSlotEmpty;
      continue;
    }
    asked = true;
    const uint32_t first = i < 3 ? kVinylLayers : kVinylLayersHigh;
    LoadShared(g, slot, uint32_t(index) + first, context, kOnDecalLoaded);
  }
  for (int j = CarBodyLoads::kStickers - 1; j >= 0; j--) {
    const RecordLayer& record = model->record.layers[6 * kStickerGroups[j / 6] + j % 6];
    LoadSlot* slot = &model->loads.stickers[j].load;
    const int32_t index = record.unknown_0;
    if (index < 0) {
      slot->state = kSlotEmpty;
      continue;
    }
    asked = true;
    const uint32_t id = record.kind == kEmblemKind ? uint32_t(index) : uint32_t(index) + kStickers;
    LoadShared(g, slot, id, context, kOnDecalLoaded);
  }
  model->loads.decals_state = 2;
  if (!asked) {
    model->loads.decals_state = 3;
  }
}

// CarModel::LoadSetA
void LoadSetA(Guest& g, CarModel* model) {
  game::ArchiveCallbackHold hold;
  const uint32_t context = AddressOf(model);
  LoadSlot& node = model->loads.model.node_slot;
  node.unknown_0 = game::CarModelAsset(kSetANodeFile, kSetAStride, uint32_t(model->record.unknown_0));
  node.unknown_8 = AssetSize(g, node.unknown_0);
  game::CarModelAllocPages(g, &node.block, uint32_t(node.unknown_8));
  if (node.unknown_8 > 0) {
    const int32_t serial = ArchiveLoad(g, node.unknown_0, node.block, kOnFileLoaded, context);
    node.state = kSlotLoading;
    node.unknown_4 = serial;
  }
  LoadSlot& body = model->loads.model.body_slots[0];
  body.unknown_0 = game::CarModelAsset(kSetABody, kSetAStride, uint32_t(model->record.unknown_0));
  body.unknown_8 = AssetSize(g, body.unknown_0);
  game::CarModelAllocPages(g, &body.block, uint32_t(body.unknown_8));
  if (body.unknown_8 != 0) {
    const int32_t serial = ArchiveLoad(g, body.unknown_0, body.block, kOnFileLoaded, context);
    body.state = kSlotLoading;
    body.unknown_4 = serial;
  } else {
    body.state = kSlotEmpty;
  }
}

// CarModel::LoadSetB: the body goes into the shared buffer, size unchecked.
void LoadSetB(Guest& g, CarModel* model) {
  game::ArchiveCallbackHold hold;
  const uint32_t context = AddressOf(model);
  LoadAllocated(g, &model->loads.model.node_slot,
                game::CarModelAsset(kSetBNodeFile, kSetBStride, uint32_t(model->record.unknown_0)), context,
                kOnFileLoadedB);
  const uint32_t buffer = SceneLoads().load_buffer;
  const uint32_t id = game::CarModelAsset(kSetBBody, kSetBStride, uint32_t(model->record.unknown_0));
  LoadSlot& body = model->loads.model.body_slots[0];
  body.unknown_0 = id;
  body.unknown_8 = AssetSize(g, id);
  body.unknown_4 = ArchiveLoad(g, id, buffer, kOnFileLoadedB, context);
  body.state = kSlotLoading;
}

// CarModel::LoadExterior
void LoadExterior(Guest& g, CarModel* model, uint32_t setup) {
  Memcpy(g, AddressOf(&model->record), setup, uint32_t(sizeof(model->record)));
  CreateSheet(g, model);
  SetTeamEmblem(model);
  // The model and its decals queued as one, as the disc's timing had it.
  game::ArchiveCallbackHold hold;
  const uint32_t set = model->first_set->model_set;
  if (set == 0) {
    LoadSetA(g, model);
  } else if (set == 1) {
    LoadSetB(g, model);
  }
  LoadDecals(g, model);
}

void ClearHeader(TGAHeader* header);

// Draws the car scene's plate image into the sheet (ReloadDecals, and
// OnFileLoaded for the first body).
bool DrawsPlateImage(const CarModel* model) { return model->record.unknown_3676[3] == 1; }

// The plate image draw's locals in its caller's frame (same offsets in
// ReloadDecals and OnFileLoaded). Vinyl::DrawDecal reads its stack arguments
// here: +96 scale, +116 pixels, +132 sheet data.
struct PlateImageLocals {
  uint8_t unknown_0[96];
  game::Vector scale;
  uint8_t unknown_112[4];
  u32_be pixels;
  uint8_t unknown_120[4];
  u32_be unknown_124;
  uint8_t unknown_128[4];
  u32_be sheet_data;
  uint8_t unknown_136[4];
  u32_be sheet_data_b;
  u32_be image_pixels;
  uint8_t unknown_148[12];
  game::Vector scale_source;
  game::Vector offsets;
  TGAHeader image;
};
GUEST_OFFSET(PlateImageLocals, pixels, 116);
GUEST_OFFSET(PlateImageLocals, sheet_data, 132);
GUEST_OFFSET(PlateImageLocals, image_pixels, 144);
GUEST_OFFSET(PlateImageLocals, offsets, 176);
GUEST_OFFSET(PlateImageLocals, image, 192);

// Vinyl::DrawDecal for the plate image: region 8, no turn. Defined with the
// rasterizer below.
void DrawSheetDecal(Guest& g, const TGAHeader& image, const game::Vector& offsets,
                    uint32_t frame);

// Draws the car scene's plate image (sub_820C4C60) over the whole sheet.
// `second_header` is another header it clears.
void DrawPlateImage(Guest& g, CarModel* model, uint32_t frame, uint32_t second_header) {
  PlateImageLocals* locals = At<PlateImageLocals>(frame);
  locals->image_pixels = 0;
  ClearHeader(&locals->image);
  ClearHeader(At<TGAHeader>(second_header));
  game::CarSceneGetTga(g, *At<game::CarScene>(*At<u32_be>(kCarScene)), guest::AddressOf(&locals->image),
                       &locals->image_pixels);
  const float one = *At<guest::f32_be>(0x82000A20);   // 1.0 (read-only)
  const float zero = *At<guest::f32_be>(0x82000A24);  // 0.0 (read-only)
  locals->scale_source = {one, one, one, one};
  locals->unknown_124 = 0;
  locals->sheet_data_b = model->loads.sheet.data_b;
  locals->sheet_data = model->loads.sheet.data;
  locals->pixels = locals->image_pixels;
  locals->offsets = {zero, zero, zero, one};
  Memcpy(g, AddressOf(&locals->scale), AddressOf(&locals->scale_source), 16);
  DrawSheetDecal(g, locals->image, locals->offsets, frame);
  // The two headers' destructors do nothing.
}

// CarModel::ReloadDecals
void ReloadDecals(Guest& g, CarModel* model) {
  constexpr uint32_t kFrameBytes = 320;  // The original's: the plate image's locals.
  guest::StackFrame frame(g.ctx, kFrameBytes);
  QueueRelease(model->first_set, model->loads.sheet);
  model->loads.decals_state = 0;
  for (int k = 0; k < 3; k++) {
    ResetSlot(&model->loads.layers[k].load);
  }
  for (int k = 0; k < 6; k++) {
    ResetSlot(&model->loads.stickers[k].load);
  }
  CreateSheet(g, model);
  if (DrawsPlateImage(model)) {
    DrawPlateImage(g, model, frame.Local(0), frame.Local(224));
  }
  SetTeamEmblem(model);
  LoadDecals(g, model);
}

// CarModel::Release
void Release(Guest& g, CarModel* model) {
  ReleaseBuffer(g, &model->loads.model.node_slot);
  SkeletonFreeNodeValues(g, reinterpret_cast<game::Skeleton*>(
                                model->loads.model.skeleton));  // Skeleton::FreeNodeValues
  for (LoadSlot& body : model->loads.model.body_slots) {
    ReleaseBuffer(g, &body);
  }
  QueueRelease(model->first_set, model->loads.sheet);
  QueueRelease(model->first_set, model->loads.plate);
  game::CarModelReset(g, model);
}

// Vinyl::ClearCorner: clears the sheet's bottom-left corner.
void ClearCorner(Guest& g, CarModel* model) {
  const SheetSize& size = Sheet();
  uint32_t row = model->loads.sheet.data + (size.height - size.corner_height) * size.width * 4;
  for (int32_t y = 0; y < int32_t(uint32_t(size.corner_height)); y++) {
    Memset(g, row, 0, size.corner_width * 4);
    row += size.width * 4;
  }
  // The host copy's corner, at its scale.
  const uint32_t height = size.height, corner_width = size.corner_width,
                 corner_height = size.corner_height;
  game::vinyl_sheet::QueueDraw(model->loads.sheet.data, [=](game::vinyl_sheet::Canvas& copy) {
    const uint32_t k = copy.scale;
    const uint32_t top = (height - corner_height) * k;
    const uint32_t width = std::min(corner_width * k, copy.width);
    for (uint32_t y = top; y < std::min(height * k, copy.height); y++) {
      std::fill_n(&copy.pixels[size_t(y) * copy.width], width, 0u);
    }
  });
}

bool AnyDecalLoading(const CarModel* model) {
  for (const DecalSlot& decal : model->loads.layers) {
    if (decal.load.state == kSlotLoading || decal.unknown_24.state == kSlotLoading) {
      return true;
    }
  }
  for (const DecalSlot& decal : model->loads.stickers) {
    if (decal.load.state == kSlotLoading || decal.unknown_24.state == kSlotLoading) {
      return true;
    }
  }
  return false;
}

void VinylDrawDecals(Guest& g, CarModel* model);
uint32_t CompressSheet(Guest& g, uint32_t width, uint32_t height, u32_be* header_at,
                       u32_be* data_at);

// CarModel::OnDecalLoaded: returns the original's r3.
uint32_t OnDecalLoaded(Guest& g, CarModel* model, uint32_t request) {
  constexpr uint32_t kArrived = 3;
  uint32_t result = request;
  auto arrive = [&](DecalSlot& decal) {
    if (uint32_t(int32_t(decal.load.unknown_4)) != request) {
      return false;
    }
    decal.load.state = kArrived;
    VinylDrawDecals(g, model);
    ResetSlot(&decal.load);
    result = AddressOf(&decal.load);
    return true;
  };
  bool found = false;
  for (DecalSlot& decal : model->loads.layers) {
    if ((found = arrive(decal))) {
      break;
    }
  }
  if (!found) {
    for (DecalSlot& decal : model->loads.stickers) {
      if (arrive(decal)) {
        break;
      }
    }
  }
  if (AnyDecalLoading(model)) {
    return result;
  }
  ClearCorner(g, model);
  result = CompressSheet(g, Sheet().width, Sheet().height, &model->loads.sheet.header,
                         &model->loads.sheet.data);  // Vinyl::Compress
  model->loads.decals_state = 3;
  return result;
}

// --- The interior, cockpit and wheels ---

// Interior::LoadParts: six consecutive ids from base + block * stride + offset.
uint32_t LoadInteriorParts(Guest& g, InteriorObject* interior, int32_t base, int32_t stride,
                           int32_t offset) {
  const uint32_t block = uint32_t(interior->head.car_model->record.unknown_0);
  game::ArchiveCallbackHold hold;
  uint32_t loading = 0;
  for (int i = 0; i < 6; i++) {
    const uint32_t id = game::CarModelAsset(uint32_t(base), uint32_t(stride), block, uint32_t(offset + i));
    loading = LoadShared(g, &interior->part_slots[i], id, AddressOf(interior), kOnInteriorPartLoaded);
  }
  return loading;
}

// Interior::Load: a cockpit's parts come from set c. The accessories load
// their own through vtable slot 1: once for set b, three times for set a
// with each answer's +808 cleared.
void LoadInterior(Guest& g, InteriorObject* interior, uint32_t setup) {
  const uint32_t accessories = game::AccessoriesGet();
  Memcpy(g, AddressOf(&interior->record), setup, uint32_t(sizeof(interior->record)));
  const uint32_t set = interior->first_set->model_set;
  const bool cockpit = interior->in_cockpit != 0;
  constexpr uint32_t kLoadSlot = 1;
  if (set == 1) {
    if (cockpit) {
      LoadInteriorParts(g, interior, kSetCBody, kSetCStride, 49);
    } else {
      LoadInteriorParts(g, interior, kSetBBody, kSetBStride, 190);
    }
    g.CallVirtual(At<u32_be>(accessories), kLoadSlot,
                  uint32_t(int32_t(interior->record.accessory)),
                  uint32_t(interior->record.unknown_116));
  } else if (set == 0) {
    if (cockpit) {
      LoadInteriorParts(g, interior, kSetCBody, kSetCStride, 49);
    } else {
      LoadInteriorParts(g, interior, kSetABody, kSetAStride, 219);
    }
    for (uint32_t i = 0; i < 3; i++) {
      const uint32_t entry = g.CallVirtual(At<u32_be>(accessories), kLoadSlot, i, 0u);
      At<InteriorAccessoryLoad>(entry)->unknown_808 = 0;
    }
  }
}

// Cockpit::LoadSetCBody: the body goes into the shared buffer, size
// unchecked; then six parts by the record's tuning choices.
uint32_t LoadCockpit(Guest& g, CockpitObject* cockpit, uint32_t setup) {
  Memcpy(g, AddressOf(&cockpit->record), setup, uint32_t(sizeof(cockpit->record)));
  const uint32_t context = AddressOf(cockpit);
  const uint32_t block = uint32_t(cockpit->head.car_model->record.unknown_0);
  game::ArchiveCallbackHold hold;
  // When the node file is empty the original formats a message nothing reads.
  LoadAllocated(g, &cockpit->loads.model.node_slot, game::CarModelAsset(kSetCNodeFile, kSetCStride, block), context,
                kOnCockpitLoaded);
  const uint32_t body_id = game::CarModelAsset(kSetCBody, kSetCStride, block);
  const uint32_t buffer = SceneLoads().load_buffer;
  LoadSlot& body = cockpit->loads.model.body_slots[0];
  body.unknown_0 = body_id;
  body.unknown_8 = AssetSize(g, body_id);
  body.unknown_4 = ArchiveLoad(g, body_id, buffer, kOnCockpitLoaded, context);
  body.state = kSlotLoading;
  // Body id + part offset + the record's choice; the cabin has no choice.
  const u32_be* choices = cockpit->record.unknown_0;
  auto part = [&](uint32_t index) { return game::CarModelAsset(kSetCBody, kSetCStride, block, index); };
  const uint32_t parts[6] = {
      part(choices[0] + 3),  part(choices[1] + 16), part(choices[2] + 19),
      part(choices[3] + 31), part(choices[4] + 36), part(35),
  };
  uint32_t loading = 0;
  for (int i = 0; i < 6; i++) {
    loading = LoadShared(g, &cockpit->loads.part_slots[i], parts[i], context, kOnCockpitLoaded);
  }
  return loading;
}

// Wheels::SetUp: set a's parts are 587 + 3i, set b's 588 + 3i; set a's in the
// parking area with --parking_area_garage_wheels.
uint32_t SetUpWheels(Guest& g, Wheels* wheels, uint32_t setup) {
  Memcpy(g, AddressOf(&wheels->record), setup, uint32_t(sizeof(wheels->record)));
  if (wheels->first_set->model_set == 0 || hooks::ParkingArea_GarageWheels()) {
    hooks::CutCarWheels_PickSetA(g, AddressOf(wheels));  // Wheels::PickSetA
  } else {
    hooks::CutCarWheels_PickSetB(g, AddressOf(wheels));  // Wheels::PickSetB
  }
  const uint32_t context = AddressOf(wheels);
  game::ArchiveCallbackHold hold;
  uint32_t loading = 0;
  for (int end = 0; end < 2; end++) {
    const bool aftermarket = wheels->record.unknown_116[end] != 0;
    LoadShared(g, &wheels->loads.slots_0[end], aftermarket ? kAftermarketTire : kTire, context,
               kOnWheelPartLoaded);
    LoadSlot* part = &wheels->loads.slots_976[end];
    LoadShared(g, part, part->unknown_0, context, kOnWheelPartLoaded);
    LoadSlot* xpr = &wheels->loads.slots_1952[end];
    LoadShared(g, xpr, xpr->unknown_0, context, kOnWheelPartLoaded);
    loading =
        LoadShared(g, &wheels->loads.slots_2088[end], kCaliper, context, kOnWheelPartLoaded);
  }
  return loading;
}

// --- Node file and body arrival ---

constexpr uint32_t kNameFormat = 0x82004FC8;  // "%s%s"
constexpr uint32_t kNumberedFormat = 0x82004F84;  // "%s%s%d"

// Texture name suffixes: set a "_inte_off", set b "_inte_on", and the
// numbered ones ("..._0" then 1 to 5).
struct InteriorSuffixes {
  uint32_t name, numbered;
};
constexpr InteriorSuffixes kSetASuffixes = {0x82004FD0, 0x82004F78};
constexpr InteriorSuffixes kSetBSuffixes = {0x82004FE8, 0x82004FDC};

// Node names whose matrices the car model keeps.
constexpr uint32_t kTireFL = 0x82004F8C, kTireFR = 0x82004F94, kTireRL = 0x82004F9C,
                   kTireRR = 0x82004FA4, kSeatL = 0x82004FAC, kSeatR = 0x82004FB4,
                   kAccessoryNull = 0x82004FBC;

constexpr uint32_t kOne = 0x82000A20;          // 1.0
constexpr uint32_t kZero = 0x82000A24;         // 0.0
constexpr uint32_t kNodeScale = 0x82001F94;    // 0.1
constexpr uint32_t kQuarterTurn = 0x82002A2C;  // -pi/2

float Constant(uint32_t address) { return *At<guest::f32_be>(address); }

// CarModel::OnFileLoaded's frame.
struct FileLoadedFrame {
  uint8_t unknown_0[224];
  game::Matrix turn;
  game::Matrix transform;
  TGAHeader plate_header;  // Cleared with the plate image's (the other at +192).
  uint8_t unknown_372[12];
  char name[1168];
};
GUEST_OFFSET(FileLoadedFrame, turn, 224);
GUEST_OFFSET(FileLoadedFrame, name, 384);
GUEST_SIZE(FileLoadedFrame, 1552);

// A node point: the position with w 1.0, scaled by 0.1 and transformed.
void NodePointFrom(Guest& g, game::Vector* point, const game::Vector& position,
                   const game::Matrix& transform) {
  *point = position;
  point->w = Constant(kOne);
  const float scale = Constant(kNodeScale);
  point->x = point->x * scale;
  point->y = point->y * scale;
  point->z = point->z * scale;
  game::VectorTransform(g, point, &transform, point);  // Vec4::Transform
}

// Node file arrived: binds and poses the skeleton, keeps the tire, seat and
// accessory node matrices, and turns their points a quarter about y into the
// car model's frame.
void NodeFileLoaded(Guest& g, CarModel* model, FileLoadedFrame* frame) {
  game::Skeleton* skeleton = At<game::Skeleton>(AddressOf(model->loads.model.skeleton));
  game::SkeletonBind(g, skeleton, (uint32_t(model->loads.model.node_slot.block)), 0u);  // Skeleton::Bind
  game::SkeletonResetPose(g, skeleton);
  game::SkeletonLocalMatrices(g, skeleton);
  game::SkeletonUpdateMatrices(g, skeleton);
  model->loads.model.node_slot.state = 3;
  const int32_t count = int32_t(game::SkeletonNodeCount(skeleton));
  struct Kept {
    uint32_t name;
    game::Matrix* matrix;
  };
  const Kept kept[6] = {{kTireFL, &model->tire_matrices[0]}, {kTireFR, &model->tire_matrices[1]},
                        {kTireRL, &model->tire_matrices[2]}, {kTireRR, &model->tire_matrices[3]},
                        {kSeatL, &model->seat_matrices[0]},  {kSeatR, &model->seat_matrices[1]}};
  int found = 0;
  for (int32_t k = 0; k < count; k++) {
    const char* name = reinterpret_cast<const char*>(skeleton->Node(uint32_t(k))->unknown_0);
    for (const Kept& keep : kept) {
      if (strcmp(At<char>(keep.name), name) == 0) {
        game::MatrixCopy(g, keep.matrix, skeleton->MatrixAt(uint32_t(k)));  // Matrix::Copy
        found++;
      }
    }
    if (strcmp(At<char>(kAccessoryNull), name) == 0) {
      model->accessory_matrix = AddressOf(skeleton->MatrixAt(uint32_t(k)));
      found++;
    }
  }

  game::Matrix identity;
  identity.right = {1.0f, 0.0f, 0.0f, 0.0f};
  identity.up = {0.0f, 1.0f, 0.0f, 0.0f};
  identity.forward = {0.0f, 0.0f, 1.0f, 0.0f};
  identity.position = {0.0f, 0.0f, 0.0f, 1.0f};
  frame->turn = identity;
  frame->transform = frame->turn;
  game::MatrixRotationY(g, &frame->turn, double(Constant(kQuarterTurn)));  // Matrix::RotationY
  game::MatrixMultiply(g, &frame->transform, &frame->transform, &frame->turn);  // Matrix::Multiply

  for (int i = 0; i < 4; i++) {
    NodePointFrom(g, &model->tire_positions[i], model->tire_matrices[i].position, frame->transform);
  }
  for (game::Vector& point : model->tire_positions) {
    point.w = Constant(kZero);
  }
  if (found == 7) {
    for (int i = 0; i < 2; i++) {
      NodePointFrom(g, &model->seat_positions[i], model->seat_matrices[i].position,
                    frame->transform);
    }
    for (game::Vector& point : model->seat_positions) {
      point.w = Constant(kZero);
    }
  }
  if (model->accessory_matrix != 0) {
    NodePointFrom(g, &model->accessory_node, At<game::Matrix>(model->accessory_matrix)->position,
                  frame->transform);
  }
}

void MakePlate(Guest& g, u32_be* header_a, u32_be* data_a, u32_be* header_b, u32_be* data_b,
               const PlateWords& words);

// Body XPR2 i arrived. Set a's own pages are freed after the XPR is made;
// set b's is the shared buffer. The first body also makes the plate and
// looks up the interior textures.
void BodyLoaded(Guest& g, CarModel* model, FileLoadedFrame* frame, int i, bool set_b,
                uint32_t buffer, const InteriorSuffixes& suffixes) {
  LoadSlot& body = model->loads.model.body_slots[i];
  texture_library::CreateXpr(g, &model->loads.model.xprs[i], set_b ? buffer : uint32_t(body.block));  // XPR::Create
  constexpr uint32_t kSetXpr = 4;
  g.CallVirtual(&model->loads.model.texture_providers[i], kSetXpr, 0u, &model->loads.model.xprs[i]);
  if (set_b) {
    body.block = 0;
    body.state = 3;
  } else {
    body.state = 3;
    FreePagesAt(g, &body.block);
    body.block = 0;
  }
  if (i != 0) {
    return;
  }
  if (DrawsPlateImage(model)) {
    DrawPlateImage(g, model, AddressOf(frame), AddressOf(&frame->plate_header));
  }

  TexturePair& plate = model->loads.plate;
  MakePlate(g, &plate.header, &plate.data, &plate.header_b, &plate.data_b,
            PlateWords::Of(model->record.part_order));

  // Interior textures: "<car><suffix>", then the numbered ones.
  XPR* xpr = &model->loads.model.xprs[0];
  model->interior_textures[0] = game::XprFindByName(xpr, frame->name);
  for (uint32_t n = 1; n < 6; n++) {
    const uint32_t car = game::tables::kCarModelNameList[uint32_t(model->record.unknown_0)];
    game::crt::Sprintf(g, frame->name, kNumberedFormat, car, suffixes.numbered, n);  // sprintf
    model->interior_textures[n] = game::XprFindByName(xpr, frame->name);
  }
}

// CarModel::OnFileLoaded and OnFileLoadedB: Archive::Load callbacks for set
// a and set b.
void FileLoaded(Guest& g, CarModel* model, uint32_t request, uint32_t buffer, bool set_b) {
  const InteriorSuffixes& suffixes = set_b ? kSetBSuffixes : kSetASuffixes;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(FileLoadedFrame)));
  FileLoadedFrame* frame = At<FileLoadedFrame>(stack.Local(0));
  const uint32_t car = game::tables::kCarModelNameList[uint32_t(model->record.unknown_0)];
  game::crt::Sprintf(g, frame->name, kNameFormat, car, suffixes.name);  // sprintf
  for (int i = 0; i < 2; i++) {
    if (uint32_t(int32_t(model->loads.model.body_slots[i].unknown_4)) == request) {
      BodyLoaded(g, model, frame, i, set_b, buffer, suffixes);
      return;
    }
  }
  if (uint32_t(int32_t(model->loads.model.node_slot.unknown_4)) == request) {
    NodeFileLoaded(g, model, frame);
  }
}

// SceneWheels::SetUp: fills in the block's (or traffic car's) defaults and
// writes them back to r4. Blocks 18 and up with both wheel numbers -1 get
// fixed wheels; any wheel other than 190 gets aftermarket tires.
void SetUpSceneWheels(Guest& g, game::SceneWheels* wheels, uint32_t setup) {
  constexpr uint32_t kFirstSet = 0x826B2B20;  // Holds the first pool set (writable).
  constexpr int32_t kStockWheel = 190;
  constexpr uint32_t kWheelsPool = 5;
  const uint32_t first = *At<u32_be>(kFirstSet);
  game::WheelsRecord& record = wheels->record;
  Memcpy(g, AddressOf(&record), setup, uint32_t(sizeof(record)));
  // The car's block. With no car model (traffic) the original reads it
  // through address 0 all the same; so does this.
  auto block = [&] {
    const auto* car_model =
        reinterpret_cast<const game::SceneCarModel*>(guest::Host(wheels->car_model.address));
    const auto* model = reinterpret_cast<const game::CarModel*>(guest::Host(car_model->model.address));
    return uint32_t(model->record.unknown_0);
  };
  if (record.unknown_68[0] == 0) {
    const game::WheelDefaults& d = record.unknown_0 == 3
                                       ? game::tables::kTrafficWheels[*At<u32_be>(wheels->traffic_record)]
                                       : game::tables::kCarWheels[block()];
    record.unknown_68[3] = d.unknown_4[0];
    record.unknown_68[4] = d.unknown_4[1];
    record.caliper_texture = d.caliper_texture;
    record.unknown_92[0] = d.unknown_16[0];
    record.unknown_92[1] = d.unknown_16[1];
    record.unknown_100[0] = d.unknown_24[0];
    record.unknown_100[1] = d.unknown_24[1];
    record.unknown_108[0] = d.unknown_32[0];
    record.unknown_108[1] = d.unknown_32[1];
    record.unknown_116[0] = d.aftermarket_tires;
    record.unknown_116[1] = d.aftermarket_tires;
  } else {
    // The record's own caliper texture is kept.
    const game::WheelDefaults& d = game::tables::kCarWheels[block()];
    record.unknown_68[3] = d.unknown_4[0];
    record.unknown_68[4] = d.unknown_4[1];
    record.unknown_92[0] = d.unknown_16[0];
    record.unknown_92[1] = d.unknown_16[1];
    record.unknown_100[0] = d.unknown_24[0];
    record.unknown_100[1] = d.unknown_24[1];
    record.unknown_108[0] = d.unknown_32[0];
    record.unknown_108[1] = d.unknown_32[1];
    record.unknown_116[0] = d.aftermarket_tires;
    record.unknown_116[1] = d.aftermarket_tires;
  }
  Memcpy(g, setup, AddressOf(&record), uint32_t(sizeof(record)));
  i32_be& front = record.unknown_16.unknown_0;
  i32_be& rear = record.unknown_32.unknown_0;
  // The fixed wheels go by the model files' block (an addon car's base's).
  if (front == -1 && rear == -1 && wheels->car_model != nullptr &&
      int32_t(game::ModelAssetBlock(block())) >= 18) {
    hooks::CutCarWheels_BlockDefault(g, game::ModelAssetBlock(block()), AddressOf(&front),
                                     AddressOf(&rear));  // Wheels::BlockDefault
  }
  if (front >= 0) {
    record.unknown_116[0] = front != kStockWheel ? 1 : 0;
  }
  if (rear >= 0) {
    record.unknown_116[1] = rear != kStockWheel ? 1 : 0;
  }
  game::ScenePoolSet* pools = At<game::ScenePoolSet>(first);
  const int32_t entry = game::ScenePoolSetClaim(pools, kWheelsPool);
  Wheels* object = At<Wheels>(guest::AddressOf(game::ScenePoolSetObject(pools, kWheelsPool, entry)));
  wheels->wheels = object;
  if (wheels->car_model != nullptr) {
    object->head.car_model = wheels->car_model->model;
  } else {
    object->traffic_record = wheels->traffic_record;
  }
  game::ScenePoolSetSetUp(g, pools, kWheelsPool, entry, guest::AddressOf(&record));
}

// CarScene::SetUp: uses the archive's shared load buffer unless the record
// has its own.
void SetUpCarScene(Guest& g, CarScene* scene, const CarSceneRecord* record, uint32_t word) {
  constexpr uint32_t kArchiveState = 0x82694DE4;  // Writable.
  scene->unknown_4996 = word;
  scene->state = 3;
  scene->model_set = record->model_set;
  scene->car_models = record->car_models;
  scene->parts = record->car_parts;
  scene->interiors = record->interiors + record->cockpits + record->traffic_cars;
  scene->cockpits = record->cockpits;
  scene->lights = record->pool4_objects;
  scene->wheels = record->wheels + record->traffic_cars + record->unknown_28;
  scene->scene_models = record->traffic_cars + record->unknown_28;
  scene->traffic = record->traffic_cars;
  scene->own_buffer = record->load_buffer;
  scene->own_buffer_size = record->load_buffer_size;
  game::PaintPaletteInit();  // PaintPalette::Init
  if (record->load_buffer == 0) {
    const game::ArchiveState& archive = *At<game::ArchiveState>(kArchiveState);
    scene->load_buffer = archive.shared_buffer;
    scene->load_buffer_size = archive.shared_buffer_size;
  } else {
    scene->load_buffer = scene->own_buffer;
    scene->load_buffer_size = scene->own_buffer_size;
  }
  game::CarSceneLoadAssets(g, *scene);

  // Second-set pools: count, object size and constructor.
  struct Pool {
    i32_be CarScene::*count;
    uint32_t bytes;
    Guest::Function* construct;
  };
  const Pool pools[8] = {
      {&CarScene::car_models, 3744, sub_820DB3E0},     // SceneCarModel
      {&CarScene::parts, 37296, sub_820E2AE0},         // SceneParts
      {&CarScene::cockpits, 4320, sub_820DC058},       // SceneCockpit
      {&CarScene::interiors, 11680, sub_820E4F30},     // SceneInterior
      {&CarScene::lights, 13168, sub_820DDCA8},        // SceneLights
      {&CarScene::wheels, 16800, sub_820ECA78},        // SceneWheels
      {&CarScene::traffic, 9808, sub_820E6A60},        // SceneTraffic
      {&CarScene::scene_models, 5120, sub_820DAFF8},   // SceneModel
  };
  for (int p = 0; p < 8; p++) {
    const int32_t count = scene->*pools[p].count;
    for (int32_t i = 0; i < count; i++) {
      const uint32_t object = VirtualAlloc(g, pools[p].bytes);
      if (object == 0) {
        continue;  // The original then stores the index at address 20.
      }
      g.Call(pools[p].construct, object, &scene->pools[p]);
      At<game::ScenePoolObjectHeader>(object)->index = i;
    }
  }
  game::ScenePoolsCreateA(g, scene->first_set, record);
}

// --- The TGA reader ---

void ClearHeader(TGAHeader* header) {
  header->id_length = 0;
  header->color_map_type = 0;
  header->image_type = 0;
  header->color_map_first = 0;
  header->color_map_length = 0;
  header->color_map_depth = 0;
  header->x_origin = 0;
  header->y_origin = 0;
  header->width = 0;
  header->height = 0;
  header->bits_per_pixel = 0;
  header->descriptor = 0;
}

void ClearImage(TGAImage* image) {
  image->file = 0;
  image->header = nullptr;
  image->pixels = 0;
  image->size = 0;
  image->width = 0;
  image->height = 0;
}

// TGAReader::TGAReader
void InitReader(Guest& g, TGAReader* reader) {
  game::StringTidy(g, &reader->name, false, 0);
  ClearHeader(&reader->header);
  ClearImage(&reader->image);
  game::StringAssign(g, &reader->name, At<char>(kEmptyText), 0u);  // string::assign
  reader->file = 0;
}

// TGA::ParseHeader: 16-bit fields are little-endian.
void ParseHeader(TGAHeader* header, const uint8_t* file) {
  auto word = [file](int at) { return uint16_t(file[at] | file[at + 1] << 8); };
  header->id_length = file[0];
  header->color_map_type = file[1];
  header->image_type = file[2];
  header->color_map_first = word(3);
  header->color_map_length = word(5);
  header->color_map_depth = file[7];
  header->x_origin = word(8);
  header->y_origin = word(10);
  header->width = word(12);
  header->height = word(14);
  header->bits_per_pixel = file[16];
  header->descriptor = file[17];
}

constexpr uint32_t kTgaHeaderBytes = 18;
constexpr uint32_t kTgaError = 4;

// TGA::RepeatPixel: a run packet. Writes the one pixel at `from` `count`
// times at `to`, then moves `from` past it and `to` past the run.
void RepeatPixel(const TGAImage* image, uint32_t count, uint32_t& to, uint32_t& from) {
  const uint32_t pixel_bytes = image->header->bits_per_pixel == 24 ? 3 : 4;
  uint8_t* out = At<uint8_t>(to);
  const uint8_t* pixel = At<uint8_t>(from);
  for (uint32_t i = 0; i < count; i++) {
    for (uint32_t b = 0; b < pixel_bytes; b++) {
      out[b] = pixel[b];
    }
    out += pixel_bytes;
  }
  from += pixel_bytes;
  to += count * pixel_bytes;
}

// TGA::CopyPixels: a raw packet. Copies `count` pixels from `from` to `to`,
// byte by byte, and moves both past them.
void CopyPixels(const TGAImage* image, uint32_t count, uint32_t& to, uint32_t& from) {
  const uint32_t pixel_bytes = image->header->bits_per_pixel == 24 ? 3 : 4;
  const uint8_t* in = At<uint8_t>(from);
  uint8_t* out = At<uint8_t>(to);
  for (uint32_t i = 0; i < count * pixel_bytes; i++) {
    out[i] = in[i];
  }
  to += count * pixel_bytes;
  from += count * pixel_bytes;
}

// TGA::DecodeRle: stops at width * height - 1 pixels, as the game counts
// them, so a 1-pixel image decodes nothing.
void DecodeRle(TGAImage* image, uint32_t source) {
  uint32_t to = image->pixels;
  uint32_t from = source;
  uint32_t decoded = 0;
  if (image->height * image->width - 1 == 0) {
    return;
  }
  do {
    const uint8_t packet = *At<uint8_t>(from);
    const uint32_t count = (packet & 0x7F) + 1;
    from += 1;
    decoded += count;
    if (packet & 0x80) {
      RepeatPixel(image, count, to, from);
    } else {
      CopyPixels(image, count, to, from);
    }
  } while (decoded < image->height * image->width - 1);
}

// TGA::Decode: 24- or 32-bit only.
uint32_t Decode(Guest& g, TGAImage* image, uint32_t file, TGAHeader* header) {
  image->header = header;
  image->file = file;
  image->width = uint16_t(header->width);
  image->height = uint16_t(header->height);
  const uint8_t bits = header->bits_per_pixel;
  if (bits != 24 && bits != 32) {
    return kTgaError;
  }
  const uint32_t pixels = image->height * image->width;
  image->size = bits == 32 ? pixels * 4 : pixels * 3;
  image->pixels = VirtualAlloc(g, image->size);
  switch (image->header->image_type) {
    case 2:
      Memcpy(g, image->pixels, file + kTgaHeaderBytes, image->size);
      return 0;
    case 10:
      DecodeRle(image, file + kTgaHeaderBytes);
      return 0;
    default:
      game::xapi::OutputDebugText(g, kTgaTypeError);  // OutputDebugStringA
      return kTgaError;
  }
}

// TGAReader::Load: 5 while it already holds a file.
uint32_t LoadReader(Guest& g, TGAReader* reader, uint32_t size, uint32_t file) {
  if (reader->file != 0) {
    return 5;
  }
  reader->file_size = size;
  reader->file = file;
  ParseHeader(&reader->header, At<uint8_t>(file));
  return Decode(g, &reader->image, reader->file, &reader->header);
}

// TGA::ToARGB: flips the bottom-up rows to top-down 32-bit ARGB; 24-bit
// pixels get alpha 255.
void ToARGB(Guest& g, const TGAImage* image, u32_be* out) {
  const bool rgb = image->header->bits_per_pixel == 24;
  const uint32_t width = image->width, height = image->height;
  *out = VirtualAlloc(g, rgb ? width * height * 4 : uint32_t(image->size));
  u32_be* to = At<u32_be>(*out);
  const uint8_t* from = At<uint8_t>(image->pixels);
  for (uint32_t y = 0; y < height; y++) {
    u32_be* row = to + width * y;
    const uint32_t source_row = (height - y - 1) * width;
    for (uint32_t x = 0; x < width; x++) {
      if (rgb) {
        const uint8_t* p = from + (source_row + x) * 3;  // B, G, R.
        row[x] = 0xFF000000u | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0];
      } else {
        const uint8_t* p = from + (source_row + x) * 4;  // B, G, R, A.
        row[x] = uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0];
      }
    }
  }
}

// TGAImage::Free: returns the original's r3.
uint32_t FreeImage(Guest& g, TGAImage* image) {
  if (image->pixels == 0) {
    return 0;
  }
  const uint32_t result = VirtualFree(g, image->pixels);
  image->pixels = 0;
  return result;
}

// TGAReader::~TGAReader
void FreeReader(Guest& g, TGAReader* reader) {
  if (reader->file != 0) {
    VirtualFree(g, reader->file);
    reader->file = 0;
  }
  FreeImage(g, &reader->image);
  game::StringTidy(g, &reader->name, true, 0);
}

// TGA::CreateImage: the caller keeps the file.
void CreateImage(Guest& g, TGAHeader* header_out, uint32_t size, uint32_t file,
                 u32_be* pixels_out) {
  guest::StackFrame frame(g.ctx, 208);  // The reader is the original's local.
  TGAReader* reader = At<TGAReader>(frame.Local(80));
  InitReader(g, reader);
  LoadReader(g, reader, size, file);
  ToARGB(g, &reader->image, pixels_out);
  Memcpy(g, AddressOf(header_out), AddressOf(&reader->header), uint32_t(sizeof(TGAHeader)));
  reader->file = 0;  // Not the reader's to free.
  FreeReader(g, reader);
}

// --- Plate images ---

// PlateImage: the car scene's shared image `index` of a kind.
uint32_t PlateImage(Guest& g, CarScene* scene, uint32_t kind, uint32_t index, uint32_t header_out,
                    u32_be* pixels_out) {
  static constexpr uint32_t kFirstOfKind[5] = {0, 4, 7, 11, 15};
  const uint32_t image = (kind < 5 ? kFirstOfKind[kind] : 0) + index;
  const AssetRecord* header = guest::Element<AssetRecord>(
      AddressOf(scene->assets.records_3668), image);
  const uint32_t result = Memcpy(g, header_out, AddressOf(header), uint32_t(sizeof(AssetRecord)));
  *pixels_out = *guest::Element<u32_be>(AddressOf(scene->assets.pages_3592), image);
  return result;
}

// A rectangle in an image of 32-bit pixels.
struct PixelRect {
  uint32_t image;  // The first pixel's address.
  uint32_t x, y;
  uint32_t pitch;  // In pixels.
};

void CopyRect(Guest& g, const PixelRect& to, const PixelRect& from, uint32_t width,
              int32_t height) {
  uint32_t target = to.image + (to.pitch * to.y + to.x) * 4;
  uint32_t source = from.image + (from.pitch * from.y + from.x) * 4;
  for (int32_t row = 0; row < height; row++) {
    Memcpy(g, target, source, width * 4);
    target += to.pitch * 4;
    source += from.pitch * 4;
  }
}

// --- Vinyl sheet software rasterizer ---

using base::TruncateToInt32;

// A 32-bit ARGB image; pitch in bytes.
struct RasterImage {
  u32_be pixels;
  i32_be width;
  i32_be height;
  i32_be pitch;
};
GUEST_SIZE(RasterImage, 16);

// The canvas; pitch in bytes.
struct RasterRegion {
  i32_be width;
  i32_be height;
  i32_be pitch;
};

// Mixes two ARGB pixels by `weight`/256. Red/blue are shifted down per
// product, alpha/green together, so results can differ by one.
uint32_t MixPixels(uint32_t a, uint32_t b, uint32_t weight) {
  constexpr uint32_t kRedBlue = 0x00FF00FF;
  const uint32_t keep = 256 - weight;
  const uint32_t red_blue = (((a & kRedBlue) * keep) >> 8 & 0x00FFFFFF) +
                            (((b & kRedBlue) * weight) >> 8 & 0x00FFFFFF);
  const uint32_t alpha_green = ((a >> 8) & kRedBlue) * keep + ((b >> 8) & kRedBlue) * weight;
  return (alpha_green & 0xFF00FF00) | (red_blue & kRedBlue);
}

// What the rasterizer samples: a decal's pixels in guest memory (the game's
// draws) ...
struct GuestImage {
  const RasterImage& image;
  int32_t Width() const { return image.width; }
  int32_t Height() const { return image.height; }
  uint32_t Pixel(int32_t x, int32_t y) const {
    return *At<u32_be>(uint32_t(image.pitch) * uint32_t(y) + image.pixels + uint32_t(x) * 4);
  }
};

// ... or a host copy of them, ARGB words in rows (the sheet's host copy's
// draws, after the game has freed its pixels). Outside it reads 0.
struct HostImage {
  const std::vector<uint32_t>& pixels;
  int32_t width, height;
  int32_t Width() const { return width; }
  int32_t Height() const { return height; }
  uint32_t Pixel(int32_t x, int32_t y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) {
      return 0;
    }
    return pixels[size_t(y) * size_t(width) + size_t(x)];
  }
};

// SoftRaster::SampleTexel: bilinear, in 256ths. A negative index clamps both
// to 0, one past the end both to the last.
template <typename Image>
uint32_t SampleFrom(const Image& image, double u, double v) {
  constexpr float kWeights = 256.0f;  // 0x82001F84 (read-only)
  int32_t x0 = TruncateToInt32(u), y0 = TruncateToInt32(v);
  const float fx = float(u - double(float(double(x0))));
  const float fy = float(v - double(float(double(y0))));
  int32_t x1 = int32_t(uint32_t(x0) + 1), y1 = int32_t(uint32_t(y0) + 1);
  if (x0 < 0) {
    x0 = x1 = 0;
  } else if (!(image.Width() > x1)) {
    x0 = x1 = image.Width() - 1;
  }
  if (y0 < 0) {
    y0 = y1 = 0;
  } else if (!(image.Height() > y1)) {
    y0 = y1 = image.Height() - 1;
  }
  const uint32_t wx = uint32_t(base::TruncateToInt64(double(fx * kWeights)));
  const uint32_t wy = uint32_t(base::TruncateToInt64(double(fy * kWeights)));
  const uint32_t top = MixPixels(image.Pixel(x0, y0), image.Pixel(x1, y0), wx);
  const uint32_t bottom = MixPixels(image.Pixel(x0, y1), image.Pixel(x1, y1), wx);
  return MixPixels(top, bottom, wy);
}

uint32_t SampleTexel(const RasterImage& image, double u, double v) {
  return SampleFrom(GuestImage{image}, u, v);
}

// Where the rasterizer draws: the game's sheet (a region of it from
// `canvas`, the region's pitch in bytes) ...
struct GuestCanvas {
  uint32_t canvas;
  const RasterRegion& region;
  int32_t Width() const { return region.width; }
  int32_t Height() const { return region.height; }
  u32_be* Pixel(int32_t x, int32_t y) const {
    return At<u32_be>(uint32_t(region.pitch) * uint32_t(y) + canvas + uint32_t(x) * 4);
  }
};

// ... or a region of the sheet's host copy (vinyl_sheet.h), `left`, `top`,
// `width` and `height` in its pixels. Pixels outside the copy are skipped.
struct HostCanvas {
  game::vinyl_sheet::Canvas& copy;
  int64_t left, top;
  int32_t width, height;
  int32_t Width() const { return width; }
  int32_t Height() const { return height; }
  uint32_t* Pixel(int32_t x, int32_t y) const {
    const int64_t px = left + x, py = top + y;
    if (px < 0 || py < 0 || px >= int64_t(copy.width) || py >= int64_t(copy.height)) {
      return nullptr;
    }
    return &copy.pixels[size_t(py) * copy.width + size_t(px)];
  }
};

// SoftRaster::BlendPixel: returns the texel.
template <typename Image, typename Canvas>
uint32_t BlendInto(const Image& image, const Canvas& canvas, int32_t x, int32_t y,
                   const guest::f32_be* texel) {
  auto* target = canvas.Pixel(x, y);
  const uint32_t below = target ? uint32_t(*target) : 0;
  const uint32_t source = SampleFrom(image, double(float(texel[0])), double(float(texel[1])));
  const uint32_t alpha = source >> 24;
  if (alpha != 0 && target) {
    *target = MixPixels(below, source, alpha);
  }
  return source;
}

uint32_t BlendPixel(const RasterImage& image, uint32_t canvas, const RasterRegion& region,
                    int32_t x, int32_t y, const guest::f32_be* texel) {
  return BlendInto(GuestImage{image}, GuestCanvas{canvas, region}, x, y, texel);
}

struct DecalPoint {
  guest::f32_be x, y;
};

// Vinyl::DecalCorner: p' = R(a)((p - c) s) + c + t. Each step is rounded to
// float and fused as in the original.
void DecalCorner(Guest& g, DecalPoint* out, const DecalPoint& p, const DecalPoint& center,
                 const DecalPoint& scale, const DecalPoint& offset, double angle) {
  const double sx = double(float(double(float(double(float(p.x)) - double(float(center.x)))) *
                                 double(float(scale.x))));
  const double sy = double(float(double(float(double(float(p.y)) - double(float(center.y)))) *
                                 double(float(scale.y))));
  g.ctx.f1.f64 = angle;
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);  // sin
  const double sine = double(float(g.ctx.f1.f64));
  g.ctx.f1.f64 = angle;
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);  // cos
  const double cosine = double(float(g.ctx.f1.f64));
  const double sin_y = double(float(sine * sy));
  const double sin_x = double(float(sine * sx));
  const double turned_x = double(float(std::fma(cosine, sx, -sin_y)));
  const double turned_y = double(float(std::fma(cosine, sy, sin_x)));
  out->x = float(double(float(turned_x + double(float(center.x)))) + double(float(offset.x)));
  out->y = float(double(float(turned_y + double(float(offset.y)))) + double(float(center.y)));
}

// a + d t in two rounded steps: two statements so the compiler can't fuse
// them, as the original doesn't.
float Along(float a, float d, float t) {
  const float step = d * t;
  return step + a;
}

// u, v, then two words copied along but not read.
struct RasterTexel {
  guest::f32_be u, v;
  u32_be unknown_8[2];
};

// Moves texels by -0.5 to their centers.
constexpr uint32_t kTexelCenters = 0x80000000;

// SoftRaster::DrawSpan: xa and xb in either order; the right end is left out.
template <typename Image, typename Canvas>
void DrawSpanInto(const Canvas& canvas, int32_t xa, int32_t xb, int32_t row,
                  const RasterTexel& texel_a, const RasterTexel& texel_b, const Image& image,
                  uint32_t flags) {
  if (row < 0 || !(canvas.Height() > row) || xa == xb) {
    return;
  }
  int32_t left = xa, right = xb;
  float u0 = texel_a.u, v0 = texel_a.v, u1 = texel_b.u, v1 = texel_b.v;
  if (!(xa < xb)) {
    left = xb;
    right = xa;
    u0 = texel_b.u, v0 = texel_b.v, u1 = texel_a.u, v1 = texel_a.v;
  }
  if (flags & kTexelCenters) {
    constexpr float kHalf = 0.5f;  // 0x82001BDC (read-only)
    u0 = u0 - kHalf;
    v0 = v0 - kHalf;
    u1 = u1 - kHalf;
    v1 = v1 - kHalf;
  }
  if (left < 0) {  // Clip left, moving the texels along.
    const float t = float(-left) / float(right - left);
    u0 = Along(u0, u1 - u0, t);
    v0 = Along(v0, v1 - v0, t);
    left = 0;
  }
  if (!(canvas.Width() > right)) {  // Clip right.
    const float t = float(right - canvas.Width()) / float(right - left);
    u1 = Along(u1, u0 - u1, t);
    v1 = Along(v1, v0 - v1, t);
    right = canvas.Width();
  }
  if (!(left < right)) {
    return;
  }
  const float du = u1 - u0, dv = v1 - v0;
  const float n = float(right - left);
  for (int32_t x = left, i = 0; x < right; x++, i++) {
    const float t = float(i) / n;
    guest::f32_be texel[2];
    texel[0] = Along(u0, du, t);
    texel[1] = Along(v0, dv, t);
    BlendInto(image, canvas, x, row, texel);
  }
}

void DrawSpan(uint32_t canvas, const RasterRegion& region, int32_t xa, int32_t xb, int32_t row,
              const RasterTexel& texel_a, const RasterTexel& texel_b, const RasterImage& image,
              uint32_t flags) {
  DrawSpanInto(GuestCanvas{canvas, region}, xa, xb, row, texel_a, texel_b, GuestImage{image},
               flags);
}

// a x + b in one rounding.
float FusedAlong(float a, float x, float b) {
  return float(std::fma(double(a), double(x), double(b)));
}

// x, y, then two words not read.
struct RasterVertex {
  guest::f32_be x, y;
  u32_be unknown_8[2];
};

// SoftRaster::DrawTriangle: vertices are sorted by y with ties kept in order.
// Each row's ends are the edges at the row's top (i / n); their texels are
// taken at the row's middle ((i + 0.5) / n) and corrected to the end pixels'
// centers.
template <typename Image, typename Canvas>
void DrawTriangleInto(const Canvas& canvas, const RasterVertex* positions,
                      const RasterTexel* texels, const Image& image, uint32_t flags) {
  constexpr float kHalf = 0.5f;  // 0x82001BDC (read-only)
  int top = 0, mid = 1, bottom = 2;
  if (!(positions[0].y <= positions[1].y)) {
    top = 1;
    mid = 0;
  }
  if (!(positions[top].y <= positions[2].y)) {
    bottom = top;
    top = 2;
  }
  if (!(positions[mid].y <= positions[bottom].y)) {
    std::swap(mid, bottom);
  }
  const RasterVertex& p_top = positions[top];
  const RasterVertex& p_mid = positions[mid];
  const RasterVertex& p_bottom = positions[bottom];
  const RasterTexel& t_top = texels[top];
  const RasterTexel& t_mid = texels[mid];
  const RasterTexel& t_bottom = texels[bottom];
  const int32_t row_top = TruncateToInt32(double(float(p_top.y) + kHalf));
  const int32_t row_mid = TruncateToInt32(double(float(p_mid.y) + kHalf));
  const int32_t row_bottom = TruncateToInt32(double(float(p_bottom.y) + kHalf));
  if (row_top == row_bottom) {
    return;
  }
  const uint32_t span_flags = (flags & 0x1FFFFFFF) | kTexelCenters;

  const float x_top = p_top.x, x_mid = p_mid.x, x_bottom = p_bottom.x;
  const float u_top = t_top.u, v_top = t_top.v;
  const float u_mid = t_mid.u, v_mid = t_mid.v;
  const float u_bottom = t_bottom.u, v_bottom = t_bottom.v;
  const float upper_rows = float(row_mid - row_top);
  const float split = upper_rows / float(row_bottom - row_top);
  const float x_split = Along(x_top, x_bottom - x_top, split);
  const float u_split = Along(u_top, u_bottom - u_top, split);
  const float v_split = Along(v_top, v_bottom - v_top, split);

  struct Edge {
    float x0, dx;  // x = x0 + dx t
    float u0, du, v0, dv;
  };
  auto draw_row = [&](int32_t row, float i, float rows, const Edge& a, const Edge& b) {
    const float t = i / rows;
    const float t_mid_row = (i + kHalf) / rows;
    const int32_t xa = TruncateToInt32(double(FusedAlong(a.dx, t, a.x0)));
    const int32_t xb = TruncateToInt32(double(FusedAlong(b.dx, t, b.x0)));
    const float xa_mid = FusedAlong(a.dx, t_mid_row, a.x0);
    const float xb_mid = FusedAlong(b.dx, t_mid_row, b.x0);
    const float ua = Along(a.u0, a.du, t_mid_row), va = Along(a.v0, a.dv, t_mid_row);
    const float ub = Along(b.u0, b.du, t_mid_row), vb = Along(b.v0, b.dv, t_mid_row);
    const float a_to_b = xb_mid - xa_mid, b_to_a = xa_mid - xb_mid;
    const float ka = ((float(xa) - xa_mid) + kHalf) / a_to_b;
    const float kb = ((float(xb) - xb_mid) + kHalf) / b_to_a;
    RasterTexel texel_a{}, texel_b{};
    texel_a.u = Along(ua, ub - ua, ka);
    texel_a.v = Along(va, vb - va, ka);
    texel_b.u = Along(ub, ua - ub, kb);
    texel_b.v = Along(vb, va - vb, kb);
    DrawSpanInto(canvas, xa, xb, row, texel_a, texel_b, image, span_flags);
  };

  if (row_top < row_mid) {
    const Edge a{x_top, x_mid - x_top, u_top, u_mid - u_top, v_top, v_mid - v_top};
    const Edge b{x_top, x_split - x_top, u_top, u_split - u_top, v_top, v_split - v_top};
    for (int32_t row = row_top, i = 0; row < row_mid; row++, i++) {
      draw_row(row, float(i), upper_rows, a, b);
    }
  }
  if (row_mid < row_bottom) {
    const float lower_rows = float(row_bottom - row_mid);
    const Edge a{x_mid, x_bottom - x_mid, u_mid, u_bottom - u_mid, v_mid, v_bottom - v_mid};
    const Edge b{x_split, x_bottom - x_split, u_split, u_bottom - u_split, v_split,
                 v_bottom - v_split};
    for (int32_t row = row_mid, i = 0; row < row_bottom; row++, i++) {
      draw_row(row, float(i), lower_rows, a, b);
    }
  }
}

void DrawTriangle(uint32_t canvas, const RasterRegion& region, const RasterVertex* positions,
                  const RasterTexel* texels, const RasterImage& image, uint32_t flags) {
  DrawTriangleInto(GuestCanvas{canvas, region}, positions, texels, GuestImage{image}, flags);
}

// The sheet's regions (writable); region 9 is the whole sheet.
struct DecalRegion {
  i32_be left, top, right, bottom;
};
GUEST_SIZE(DecalRegion, 16);
constexpr uint32_t kDecalRegions = 0x825F2A00;
constexpr uint32_t kDecalRegionCount = 10;

// The decal's triangles again into the sheet's host copy, at its scale: the
// region and the corners scaled (exactly: the scale is a power of 2), the
// texels as they are, so each pixel samples the decal at its own center.
// Runs on vinyl_sheet.cpp's thread.
void DrawScaled(game::vinyl_sheet::Canvas& copy, const DecalRegion& region,
                const RasterVertex* corners, const RasterTexel* texels, const HostImage& image) {
  const int64_t k = copy.scale;
  // The region's sides as the game's 32-bit sums give them, scaled.
  auto side = [&](int32_t from, int32_t to) {
    const int64_t pixels = int64_t(int32_t(uint32_t(to) - uint32_t(from))) * k;
    return int32_t(std::clamp<int64_t>(pixels, INT32_MIN, INT32_MAX));
  };
  const HostCanvas canvas{copy, int64_t(region.left) * k, int64_t(region.top) * k,
                          side(region.left, region.right), side(region.top, region.bottom)};
  RasterVertex scaled[4] = {};
  for (int i = 0; i < 4; i++) {
    scaled[i].x = float(corners[i].x) * float(k);
    scaled[i].y = float(corners[i].y) * float(k);
  }
  for (int i = 0; i < 2; i++) {
    DrawTriangleInto(canvas, &scaled[i], &texels[i], image, 0);
  }
}

// A decal's stack arguments in its caller's frame.
struct DrawDecalArguments {
  uint8_t unknown_0[96];
  DecalPoint scale;  // +96
  uint8_t unknown_104[12];
  u32_be pixels;  // +116
  uint8_t unknown_120[12];
  u32_be sheet;  // +132: sheet data.
};
GUEST_OFFSET(DrawDecalArguments, pixels, 116);
GUEST_OFFSET(DrawDecalArguments, sheet, 132);

// Vinyl::DrawDecal: a quad turned about the decal's center into one of the
// sheet's regions, drawn as two triangles; mirrored swaps the texels' left
// and right. The region's rectangle is copied to the original's frame (+80);
// a region past 9 copies none, and the rectangle is what that spot held (the
// last decal's rectangle when there was one).
void DrawDecal(Guest& g, uint32_t region_index, bool mirrored, const TGAHeader& header,
               const DecalPoint& place, double angle, const DrawDecalArguments& arguments) {
  constexpr float kHalf = 0.5f;  // 0x82001BDC (read-only)
  constexpr uint32_t kFrameBytes = 400;
  constexpr uint32_t kRegionAt = 80;
  const float zero = *At<guest::f32_be>(0x82000A24);  // 0.0 (read-only)
  guest::StackFrame stack(g.ctx, kFrameBytes);
  DecalRegion* rectangle = At<DecalRegion>(stack.Local(kRegionAt));
  if (region_index < kDecalRegionCount) {
    *rectangle = *guest::Element<DecalRegion>(kDecalRegions, region_index);
  }
  const DecalRegion region = *rectangle;
  const int32_t width = uint16_t(header.width), height = uint16_t(header.height);
  const int32_t region_width = region.right - region.left;
  const int32_t region_height = region.bottom - region.top;
  const float w = float(width), h = float(height);

  const DecalPoint scale = arguments.scale;
  RasterVertex corners[4] = {};
  corners[0].x = zero;
  corners[0].y = zero;
  corners[1].x = w;
  corners[1].y = zero;
  corners[2].x = zero;
  corners[2].y = h;
  corners[3].x = w;
  corners[3].y = h;
  DecalPoint center, offset;
  center.x = w * kHalf;
  center.y = h * kHalf;
  offset.x = FusedAlong(float(region_width), kHalf, float(place.x) - float(center.x));
  offset.y = FusedAlong(float(region_height), kHalf, float(place.y) - float(center.y));
  for (RasterVertex& corner : corners) {
    DecalPoint* point = reinterpret_cast<DecalPoint*>(&corner);
    DecalCorner(g, point, *point, center, scale, offset, angle);
  }

  const float u[4] = {zero, w, zero, w};
  const float v[4] = {zero, zero, h, h};
  RasterTexel texels[4] = {};
  for (int k = 0; k < 4; k++) {
    const int from = mirrored ? (k ^ 1) : k;
    texels[k].u = u[from];
    texels[k].v = v[from];
  }

  RasterRegion target;
  target.width = region_width;
  target.height = region_height;
  const uint32_t sheet_pitch = Sheet().width * 4;
  target.pitch = int32_t(sheet_pitch);
  RasterImage image;
  image.width = width;
  image.height = height;
  image.pitch = width * 4;
  image.pixels = arguments.pixels;
  const uint32_t canvas =
      sheet_pitch * uint32_t(region.top) + uint32_t(region.left) * 4 + arguments.sheet;
  // The sheet's host copy (started from the sheet before this decal): the
  // same decal, drawn on vinyl_sheet.cpp's thread from a copy of its pixels.
  const bool copying =
      game::vinyl_sheet::StartCopy(arguments.sheet, Sheet().width, Sheet().height);
  for (int k = 0; k < 2; k++) {
    DrawTriangle(canvas, target, &corners[k], &texels[k], image, 0);
  }
  if (copying) {
    std::vector<uint32_t> pixels(size_t(std::max(width, 0)) * size_t(std::max(height, 0)));
    const u32_be* from = At<u32_be>(image.pixels);
    for (size_t i = 0; from && i < pixels.size(); i++) {
      pixels[i] = from[i];
    }
    std::array<RasterVertex, 4> at;
    std::array<RasterTexel, 4> from_texels;
    std::copy_n(corners, 4, at.begin());
    std::copy_n(texels, 4, from_texels.begin());
    game::vinyl_sheet::QueueDraw(
        arguments.sheet, [=, pixels = std::move(pixels)](game::vinyl_sheet::Canvas& copy) {
          DrawScaled(copy, region, at.data(), from_texels.data(), HostImage{pixels, width, height});
        });
  }
  // The header's destructor does nothing.
}

void DrawSheetDecal(Guest& g, const TGAHeader& image, const game::Vector& offsets,
                    uint32_t frame) {
  constexpr uint32_t kSheetRegion = 8;
  const float zero = *At<guest::f32_be>(0x82000A24);  // 0.0 (read-only)
  DecalPoint place;
  place.x = offsets.x;
  place.y = offsets.y;
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  DrawDecal(g, kSheetRegion, false, image, place, double(zero), *At<DrawDecalArguments>(frame));
}

// Vinyl::DrawDecals' frame: Vinyl::DrawDecal's stack arguments, the decoded
// decal's pixels and TGA header.
struct DrawDecalsFrame {
  uint8_t unknown_0[96];
  game::Vector scale;
  uint8_t unknown_112[4];
  u32_be pixels;  // +116
  uint8_t unknown_120[4];
  u32_be unknown_124;
  uint8_t unknown_128[4];
  u32_be sheet_data;  // +132
  uint8_t unknown_136[4];
  u32_be sheet_data_b;  // +140
  u32_be decal_pixels;  // +144: TGA::CreateImage's.
  uint8_t unknown_148[44];
  TGAHeader header;   // +192
  uint8_t unknown_212[44];
  TGAHeader unknown_256;  // Cleared with the header, not used.
  uint8_t unknown_276[92];
};
GUEST_OFFSET(DrawDecalsFrame, scale, 96);
GUEST_OFFSET(DrawDecalsFrame, decal_pixels, 144);
GUEST_OFFSET(DrawDecalsFrame, header, 192);
GUEST_OFFSET(DrawDecalsFrame, unknown_256, 256);
GUEST_SIZE(DrawDecalsFrame, 368);

// Vinyl::DrawDecals: a 1024x1024 layer is the whole sheet; layers 0-2 go
// into layer 0's region, layers 3-5 into both regions 1 and 2; a sticker into
// its record's region.
void DrawDecals(Guest& g, CarModel* model) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(DrawDecalsFrame)));
  DrawDecalsFrame* frame = At<DrawDecalsFrame>(stack.Local(0));
  const float zero = *At<guest::f32_be>(0x82000A24);  // 0.0 (read-only)
  const float one = *At<guest::f32_be>(0x82000A20);   // 1.0 (read-only)
  const DrawDecalArguments& arguments = *At<DrawDecalArguments>(stack.Local(0));
  auto arrived = [](const DecalSlot& decal) { return decal.load.state > 2; };

  auto decode = [&](DecalSlot& decal) {
    CreateImage(g, &frame->header, decal.load.unknown_8, decal.load.block, &frame->decal_pixels);
    ReleaseBuffer(g, &decal.load);
  };
  auto set_arguments = [&](const game::Vector& scale) {
    frame->unknown_124 = 0;
    frame->sheet_data_b = model->loads.sheet.data_b;
    frame->sheet_data = model->loads.sheet.data;
    frame->pixels = frame->decal_pixels;
    frame->scale = scale;
  };
  auto place_of = [](const game::Vector& offset) {
    DecalPoint place;
    place.x = offset.x;
    place.y = offset.y;
    return place;
  };

  for (int k = 0; k < CarBodyLoads::kLayers; k++) {
    frame->decal_pixels = 0;
    ClearHeader(&frame->header);
    ClearHeader(&frame->unknown_256);
    DecalSlot& decal = model->loads.layers[k];
    const game::RecordLayer& record = model->record.layers[k];
    if (!arrived(decal)) {
      continue;
    }
    decode(decal);
    const DecalPoint place = place_of(record.unknown_16);
    const double angle = double(float(record.unknown_32));
    if (uint16_t(frame->header.width) == 1024 && uint16_t(frame->header.height) == 1024) {
      constexpr uint32_t kWholeSheet = 9;
      set_arguments(game::Vector{one, one, one, one});
      DecalPoint origin;
      origin.x = zero;
      origin.y = zero;
      DrawDecal(g, kWholeSheet, false, frame->header, origin, double(zero), arguments);
    } else if (k < 3) {
      set_arguments(record.unknown_48);
      DrawDecal(g, uint32_t(model->record.layers[0].kind), false, frame->header, place, angle,
                arguments);
    } else {
      for (uint32_t region : {1u, 2u}) {
        set_arguments(record.unknown_48);
        DrawDecal(g, region, false, frame->header, place, angle, arguments);
      }
    }
    VirtualFree(g, frame->decal_pixels);
  }

  for (int j = 0; j < CarBodyLoads::kStickers; j++) {
    frame->decal_pixels = 0;
    ClearHeader(&frame->header);
    ClearHeader(&frame->unknown_256);
    DecalSlot& decal = model->loads.stickers[j];
    if (!arrived(decal)) {
      continue;
    }
    decode(decal);
    const game::RecordLayer& record = model->record.layers[6 * kStickerGroups[j / 6] + j % 6];
    set_arguments(record.unknown_48);
    DrawDecal(g, record.kind, record.unknown_4 != 0, frame->header, place_of(record.unknown_16),
              double(float(record.unknown_32)), arguments);
    VirtualFree(g, frame->decal_pixels);
  }
}

// Vinyl::DrawDecals wrapper.
void VinylDrawDecals(Guest& g, CarModel* model) {
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  DrawDecals(g, model);
}

// Vinyl::Compress's frame: XGCompressSurface's stack arguments, the new
// texture, and both surfaces' locked rects and descriptions.
struct CompressFrame {
  struct LockedRect {
    u32_be pitch;
    u32_be bits;
  };
  // D3DSURFACE_DESC
  struct SurfaceDesc {
    u32_be unknown_0[6];
    u32_be width;
    u32_be height;
  };
  uint8_t unknown_0[80];
  u32_be unknown_80;
  u32_be source_format;  // +84
  u32_be unknown_88;
  u32_be source_rect;  // +92: none.
  u32_be unknown_96;
  u32_be flags;  // +100
  uint8_t unknown_104[8];
  u32_be texture;  // +112
  u32_be data;
  LockedRect sheet;    // +120
  LockedRect locked;  // +128
  uint8_t unknown_136[8];
  SurfaceDesc desc;        // +144
  SurfaceDesc sheet_desc;  // +176
  uint8_t unknown_208[64];
};
GUEST_OFFSET(CompressFrame, source_format, 84);
GUEST_OFFSET(CompressFrame, texture, 112);
GUEST_OFFSET(CompressFrame, desc, 144);
GUEST_SIZE(CompressFrame, 272);

// Vinyl::Compress: compresses the sheet to DXT5 and replaces it. Returns
// Texture::Free's r3. The host compresses it and hands the renderer its BC7
// (vinyl_sheet.h).
uint32_t CompressSheet(Guest& g, uint32_t width, uint32_t height, u32_be* header_at,
                       u32_be* data_at) {
  constexpr uint32_t kDxt5 = 0x1A200054;
  constexpr uint32_t kLockReadOnly = 0x10;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(CompressFrame)));
  CompressFrame* frame = At<CompressFrame>(stack.Local(0));
  frame->texture = 0;
  frame->data = 0;
  frame->sheet = {};
  frame->locked = {};
  CreateTexture(g, kDxt5, width, height, &frame->texture, &frame->data);
  const uint32_t texture = frame->texture;
  const uint32_t surface =
      renderer::device::TextureSurfaceLevel(g, texture, 0u);  // Texture::GetSurfaceLevel
  renderer::device::LockSurfaceRect(g, At<renderer::device::SurfaceHeader>(surface),
                                    reinterpret_cast<renderer::device::LockedRect*>(&frame->locked),
                                    0u, 0u);  // Surface::LockRect
  const uint32_t sheet = renderer::device::TextureSurfaceLevel(g, uint32_t(*header_at), 0u);
  renderer::device::LockSurfaceRect(g, At<renderer::device::SurfaceHeader>(sheet),
                                    reinterpret_cast<renderer::device::LockedRect*>(&frame->sheet),
                                    0u, kLockReadOnly);
  frame->desc = {};
  renderer::device::DescribeSurface(
      At<renderer::device::SurfaceHeader>(surface),
      reinterpret_cast<renderer::device::SurfaceDescription*>(&frame->desc));  // Surface::GetDesc
  frame->sheet_desc = {};
  renderer::device::DescribeSurface(
      At<renderer::device::SurfaceHeader>(sheet),
      reinterpret_cast<renderer::device::SurfaceDescription*>(&frame->sheet_desc));
  const uint32_t desc_width = frame->desc.width, desc_height = frame->desc.height;
  if (game::vinyl_sheet::CanCompress(desc_width, desc_height)) {
    // On the host (vinyl_sheet.cpp): the stack argument words aren't written.
    game::vinyl_sheet::Compress(uint32_t(*data_at), uint32_t(frame->sheet.bits),
                                uint32_t(frame->sheet.pitch), desc_width, desc_height,
                                uint32_t(frame->locked.bits), uint32_t(frame->locked.pitch), kDxt5);
  } else {
    // XGCompressSurface's stack arguments: only the three words the original
    // stores (the slots' high words are the frame's). The game's sheet is
    // always 1024 x 1024 (0x825F2520, never written), so the host always
    // compresses it.
    frame->source_format = kSheetFormat;
    frame->source_rect = 0;
    frame->flags = 1;
    g.ctx.f1.f64 = double(*At<guest::f32_be>(0x82000A24));  // 0.0 (read-only)
  // XGCompressSurface
  }
  renderer::device::UnlockSurfaceRect(
      At<renderer::device::SurfaceHeader>(surface));  // Surface::UnlockRect
  renderer::device::UnlockSurfaceRect(At<renderer::device::SurfaceHeader>(sheet));
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(surface));  // Resource::Release
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(sheet));
  const uint32_t result = TextureFree(g, header_at, data_at);
  *header_at = texture;
  *data_at = frame->data;
  return result;
}

// --- License plate ---

// Where each slot goes on the plate; width and height come from the images
// (writable).
struct PlateSlot {
  i32_be x, y, width, height;
};
GUEST_SIZE(PlateSlot, 16);
constexpr uint32_t kPlateSlots = 0x825F2AA0;
constexpr int kPlateSlotCount = 11;

// Slot 1's character to its image cell: six (bound, offset) pairs.
constexpr uint32_t kKanaCells = 0x8200662C;

// PlateImage kinds.
enum PlateKind : uint32_t {
  kPlateRegion = 0, kPlateDigits = 2, kPlateSmall = 4, kPlateKana = 3, kPlateBase = 1,
};

// CarModel::MakePlate's frame.
struct MakePlateFrame {
  uint8_t unknown_0[128];
  TGAHeader base;     // +128
  uint8_t unknown_148[12];
  TGAHeader digits;   // +160
  uint8_t unknown_180[12];
  TGAHeader region;   // +192
  uint8_t unknown_212[12];
  TGAHeader small;    // +224
  uint8_t unknown_244[12];
  TGAHeader kana;     // +256
  uint8_t unknown_276[188];
  u32_be locked_pitch;  // +464 (D3DLOCKED_RECT)
  u32_be locked_bits;
  uint8_t unknown_472[696];
};
GUEST_OFFSET(MakePlateFrame, base, 128);
GUEST_OFFSET(MakePlateFrame, region, 192);
GUEST_OFFSET(MakePlateFrame, kana, 256);
GUEST_OFFSET(MakePlateFrame, locked_pitch, 464);
GUEST_SIZE(MakePlateFrame, 1168);

int32_t KanaCell(int32_t kana) {
  struct Pair {
    i32_be bound, offset;
  };
  const Pair* pairs = At<Pair>(kKanaCells);
  for (int k = 0; k < 6; k++) {
    if (pairs[k].bound >= kana) {
      return k == 0 ? kana : pairs[k - 1].offset + kana;
    }
  }
  return kana + 15;
}

// CarModel::MakePlate: slot 0, the region's mark, goes into B only.
void MakePlate(Guest& g, u32_be* header_a, u32_be* data_a, u32_be* header_b, u32_be* data_b,
               const PlateWords& words) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(MakePlateFrame)));
  MakePlateFrame* frame = At<MakePlateFrame>(stack.Local(0));
  CarScene* scene = &SceneLoads();
  ClearHeader(&frame->region);
  ClearHeader(&frame->base);
  ClearHeader(&frame->digits);
  ClearHeader(&frame->small);
  ClearHeader(&frame->kana);
  const uint32_t set = uint32_t(words.image_set);
  u32_be region_pixels, digits_pixels, small_pixels, kana_pixels, base_pixels;
  PlateImage(g, scene, kPlateRegion, set, AddressOf(&frame->region), &region_pixels);
  PlateImage(g, scene, kPlateDigits, set, AddressOf(&frame->digits), &digits_pixels);
  PlateImage(g, scene, kPlateSmall, set, AddressOf(&frame->small), &small_pixels);
  PlateImage(g, scene, kPlateKana, set, AddressOf(&frame->kana), &kana_pixels);
  PlateImage(g, scene, kPlateBase, words.image_set >= 2 ? set - 1 : 0, AddressOf(&frame->base),
             &base_pixels);

  struct Rect {
    int32_t x, y, width, height;
  };
  Rect slots[kPlateSlotCount];
  const PlateSlot* table = At<PlateSlot>(kPlateSlots);
  for (int i = 0; i < kPlateSlotCount; i++) {
    slots[i] = {table[i].x, table[i].y, table[i].width, table[i].height};
    if (i == 0 || i == 5) {
      slots[i].width = int32_t(uint16_t(frame->region.width)) / 6;
      slots[i].height = int32_t(uint16_t(frame->region.height)) / 6;
    } else if (i == 1) {
      slots[i].width = int32_t(uint16_t(frame->kana.width)) / 12;
      slots[i].height = int32_t(uint16_t(frame->kana.height)) / 10;
    } else if (i < 5) {
      slots[i].width = int32_t(uint16_t(frame->small.width)) / 10;
      slots[i].height = uint16_t(frame->small.height);
    } else {
      slots[i].width = 48;
      slots[i].height = uint16_t(frame->digits.height);
    }
  }

  // A's top-level pitch.
  const uint32_t width = uint16_t(frame->base.width), height = uint16_t(frame->base.height);
  CreateTexture(g, kSheetFormat, width, height, header_a, data_a);
  CreateTexture(g, kSheetFormat, width, height, header_b, data_b);
  const uint32_t surface = renderer::device::TextureSurfaceLevel(g, uint32_t(*header_a),
                                                                 0u);  // Texture::GetSurfaceLevel
  renderer::device::LockSurfaceRect(
      g, At<renderer::device::SurfaceHeader>(surface),
      reinterpret_cast<renderer::device::LockedRect*>(&frame->locked_pitch), 0u,
      0u);  // Surface::LockRect
  const uint32_t pitch = frame->locked_pitch;
  renderer::device::UnlockSurfaceRect(
      At<renderer::device::SurfaceHeader>(surface));  // Surface::UnlockRect
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(surface));  // Resource::Release

  uint32_t row_a = *data_a, row_b = *data_b, source = base_pixels;
  for (int32_t y = 0; y < int32_t(height); y++) {
    Memcpy(g, row_a, source, width * 4);
    Memcpy(g, row_b, source, width * 4);
    row_a += pitch & ~3u;
    row_b += pitch & ~3u;
    source += width * 4;
  }

  const uint32_t plate_pitch = pitch / 4;
  auto copy = [&](const Rect& slot, int32_t w, int32_t h, uint32_t pixels,
                  const TGAHeader& image, int32_t source_x, int32_t source_y, bool both) {
    const PixelRect from{pixels, uint32_t(source_x), uint32_t(source_y),
                         uint32_t(uint16_t(image.width))};
    if (both) {
      CopyRect(g, PixelRect{*data_a, uint32_t(slot.x), uint32_t(slot.y), plate_pitch}, from,
               uint32_t(w), h);
    }
    CopyRect(g, PixelRect{*data_b, uint32_t(slot.x), uint32_t(slot.y), plate_pitch}, from,
             uint32_t(w), h);
  };
  constexpr int32_t kNone = 12;
  for (int i = 0; i < kPlateSlotCount; i++) {
    const Rect& slot = slots[i];
    switch (i) {
      case 0:  // The region's mark, sixth row.
        copy(slot, 30, 33, region_pixels, frame->region, 0, 5 * slot.height, false);
        break;
      case 1: {
        const int32_t cell = KanaCell(words.kana);
        copy(slot, slot.width, slot.height, kana_pixels, frame->kana, cell % 12 * slot.width,
             cell / 12 * slot.height, true);
        break;
      }
      case 2:
      case 3:
      case 4: {
        const int32_t pick = words.small[i - 2];
        if (pick != kNone) {
          copy(slot, slot.width, slot.height, small_pixels, frame->small, pick * slot.width, 0,
               true);
        }
        break;
      }
      case 5:
        copy(slot, slot.width, slot.height, region_pixels, frame->region,
             words.region % 6 * slot.width, words.region / 6 * slot.height, true);
        break;
      case 8:
        if (words.separator != kNone) {
          copy(slot, 25, slot.height, digits_pixels, frame->digits, 528, 0, true);
        }
        break;
      default: {
        const int32_t digit = i < 8 ? words.digits_a[i - 6] : words.digits_b[i - 9];
        copy(slot, 48, slot.height, digits_pixels, frame->digits, digit * 48, 0, true);
        break;
      }
    }
  }
  // The headers' destructors do nothing.
}

// CarModel::SetVinylTextures: the car model is read again for each part.
void SetCockpitVinylTextures(Guest& g, CockpitObject* cockpit) {
  for (game::PartModel& part : cockpit->loads.parts) {
    const CarModel* model = cockpit->head.car_model;
    game::ModelSetVinylTextures(&part, uint32_t(model->loads.sheet.header), uint32_t(model->loads.sheet.header_b));
  }
}

}  // namespace

// TGA::CreateImage (sub_820ECC58)
void game::TgaCreateImage(Guest& g, TGAHeader* header_out, uint32_t size, uint32_t file,
                          u32_be* pixels_out) {
  CreateImage(g, header_out, size, file, pixels_out);
}

// --- Used by other files ---

namespace game {

void LoadSlotReset(LoadSlot* slot) { ResetSlot(slot); }

uint32_t LoadSlotLoad(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context, uint32_t callback) {
  return LoadAllocated(g, slot, id, context, callback);
}

uint32_t LoadSlotLoadShared(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context,
                            uint32_t callback) {
  return LoadShared(g, slot, id, context, callback);
}

uint32_t LoadSlotReleaseBuffer(Guest& g, LoadSlot* slot) { return ReleaseBuffer(g, slot); }

void DeferRelease(ScenePoolSet* set, const TexturePair& textures) { QueueRelease(set, textures); }

void TextureCreate(Guest& g, uint32_t format, uint32_t width, uint32_t height, u32_be* header_out,
                   u32_be* data_out) {
  CreateTexture(g, format, width, height, header_out, data_out);
}

// TGAHeader::Clear (sub_820EEA30) and CarScene::SetUp (sub_820C8B88).
void TgaClearHeader(TGAHeader* header) { ClearHeader(header); }
void CarSceneSetUp(Guest& g, CarScene* scene, const CarSceneRecord* record, uint32_t word) {
  SetUpCarScene(g, scene, record, word);
}

void CarModelRelease(Guest& g, CarModel* model) { Release(g, model); }

void CarModelReloadDecals(Guest& g, CarModel* model) { ReloadDecals(g, model); }

void CarModelMakePlate(Guest& g, u32_be* header_a, u32_be* data_a, u32_be* header_b,
                       u32_be* data_b, const PlateWords& words) {
  MakePlate(g, header_a, data_a, header_b, data_b, words);
}

void CockpitSetVinylTextures(Guest& g, CockpitObject* cockpit) {
  SetCockpitVinylTextures(g, cockpit);
}

// SceneWheels::SetUp
void SceneWheelsSetUp(Guest& g, SceneWheels* wheels, uint32_t setup) {
  SetUpSceneWheels(g, wheels, setup);
}

// Texture::Free
uint32_t TextureFree(Guest& g, u32_be* header, u32_be* data) {
  vinyl_sheet::Forget(*data);  // a vinyl sheet's host copy and host texture
  if (*header != 0) {
    VirtualFree(g, *header);
    *header = 0;
  }
  uint32_t result = 0;
  if (*data != 0) {
    result = *data;  // XPhysicalFree leaves the address as its result
    memory::FreePhysical(result);
    *data = 0;
  }
  return result;
}

}  // namespace game

#define SBX_CAR_MODELS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// --- Load slots ---

// LoadSlot::Reset: returns r3.
extern "C" GUEST_FUNC(sub_820D04F0) {
  SBX_CAR_MODELS_FALLBACK(sub_820D04F0)
  ResetSlot(At<LoadSlot>(ctx.r3.u32));
}

// LoadSlot::Load: r3 slot, r4 asset id, r5 context, r6 callback.
extern "C" GUEST_FUNC(sub_820D0588) {
  SBX_CAR_MODELS_FALLBACK(sub_820D0588)
  ctx.r3.u64 = LoadAllocated(g, At<LoadSlot>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// LoadSlot::LoadShared
extern "C" GUEST_FUNC(sub_820D0620) {
  SBX_CAR_MODELS_FALLBACK(sub_820D0620)
  ctx.r3.u64 = LoadShared(g, At<LoadSlot>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// LoadSlot::ReleaseBuffer
extern "C" GUEST_FUNC(sub_820D0518) {
  SBX_CAR_MODELS_FALLBACK(sub_820D0518)
  ctx.r3.u64 = ReleaseBuffer(g, At<LoadSlot>(ctx.r3.u32));
}

// DeferRelease: r3 first pool set, r4-r7 the four words. Returns r3.
extern "C" GUEST_FUNC(sub_820C3D60) {
  SBX_CAR_MODELS_FALLBACK(sub_820C3D60)
  TexturePair words;
  words.header = ctx.r4.u32;
  words.data = ctx.r5.u32;
  words.header_b = ctx.r6.u32;
  words.data_b = ctx.r7.u32;
  QueueRelease(At<ScenePoolSet>(ctx.r3.u32), words);
}

// FreePagesAt: r4 points at the buffer's address.
extern "C" GUEST_FUNC(sub_820C3AF0) {
  SBX_CAR_MODELS_FALLBACK(sub_820C3AF0)
  ctx.r3.u64 = FreePagesAt(g, At<u32_be>(ctx.r4.u32));
}

// --- Car model ---

// TeamEmblem: r4 the car's block; r3 and r5 not read.
extern "C" GUEST_FUNC(sub_820D3998) {
  SBX_CAR_MODELS_FALLBACK(sub_820D3998)
  ctx.r3.s64 = TeamEmblem(int32_t(game::ModelAssetBlock(ctx.r4.u32)));  // an addon block: its base's
}

// CarModel::LoadSetA and LoadSetB: the returned r3 isn't read.
extern "C" GUEST_FUNC(sub_820D5680) {
  SBX_CAR_MODELS_FALLBACK(sub_820D5680)
  LoadSetA(g, At<CarModel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D5768) {
  SBX_CAR_MODELS_FALLBACK(sub_820D5768)
  LoadSetB(g, At<CarModel>(ctx.r3.u32));
}

// CarModel::LoadDecals: returns 1.
extern "C" GUEST_FUNC(sub_820D57F8) {
  SBX_CAR_MODELS_FALLBACK(sub_820D57F8)
  LoadDecals(g, At<CarModel>(ctx.r3.u32));
  ctx.r3.u64 = 1;
}

// CarModel::LoadExterior: r4 the 3,696-byte set-up. Returns 1.
extern "C" GUEST_FUNC(sub_820D5B70) {
  SBX_CAR_MODELS_FALLBACK(sub_820D5B70)
  LoadExterior(g, At<CarModel>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = 1;
}

// CarModel::ReloadDecals: returns 1.
extern "C" GUEST_FUNC(sub_820D59C8) {
  SBX_CAR_MODELS_FALLBACK(sub_820D59C8)
  ReloadDecals(g, At<CarModel>(ctx.r3.u32));
  ctx.r3.u64 = 1;
}

// CarModel::Release
extern "C" GUEST_FUNC(sub_820D41A8) {
  SBX_CAR_MODELS_FALLBACK(sub_820D41A8)
  Release(g, At<CarModel>(ctx.r3.u32));
}

// CarModel::SetVinylTextures: r3 a cockpit body, its car model at +24.
extern "C" GUEST_FUNC(sub_820D5C30) {
  SBX_CAR_MODELS_FALLBACK(sub_820D5C30)
  game::CockpitSetVinylTextures(g, At<CockpitObject>(ctx.r3.u32));
}

// CarModel::OnDecalLoaded: r3 the request, r6 the car model.
extern "C" GUEST_FUNC(sub_820D53F8) {
  SBX_CAR_MODELS_FALLBACK(sub_820D53F8)
  ctx.r3.u64 = OnDecalLoaded(g, At<CarModel>(ctx.r6.u32), ctx.r3.u32);
}

// Vinyl::ClearCorner
extern "C" GUEST_FUNC(sub_820D3920) {
  SBX_CAR_MODELS_FALLBACK(sub_820D3920)
  ClearCorner(g, At<CarModel>(ctx.r3.u32));
}

// --- Textures ---

// Texture::Create: r3 format, r4-r5 size, r6-r7 header and data outs.
// Returns 1.
extern "C" GUEST_FUNC(sub_820ECB40) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECB40)
  CreateTexture(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r6.u32),
                At<u32_be>(ctx.r7.u32));
  ctx.r3.u64 = 1;
}

// Texture::Free: r3-r4 point at the header and data addresses.
extern "C" GUEST_FUNC(sub_820ECC00) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECC00)
  ctx.r3.u64 = TextureFree(g, At<u32_be>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// --- Interior, cockpit and wheels ---

// Interior::LoadParts: r4 base id, r5 stride, r6 offset.
extern "C" GUEST_FUNC(sub_820D73E0) {
  SBX_CAR_MODELS_FALLBACK(sub_820D73E0)
  ctx.r3.u64 =
      LoadInteriorParts(g, At<InteriorObject>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

// Interior::Load: r4 the 120-byte set-up.
extern "C" GUEST_FUNC(sub_820D7660) {
  SBX_CAR_MODELS_FALLBACK(sub_820D7660)
  LoadInterior(g, At<InteriorObject>(ctx.r3.u32), ctx.r4.u32);
}

// Cockpit::LoadSetCBody: r4 the 144-byte set-up.
extern "C" GUEST_FUNC(sub_820D6498) {
  SBX_CAR_MODELS_FALLBACK(sub_820D6498)
  ctx.r3.u64 = LoadCockpit(g, At<CockpitObject>(ctx.r3.u32), ctx.r4.u32);
}

// Wheels::SetUp: r4 the 156-byte set-up. The original's fallback forces
// model set 0 for the call when the parking area wants garage wheels.
extern "C" GUEST_FUNC(sub_820D8DD8) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = SetUpWheels(g, At<Wheels>(ctx.r3.u32), ctx.r4.u32);
}

// CarModel::OnFileLoaded and OnFileLoadedB: r3 the request, r4 its buffer,
// r6 the car model.
extern "C" GUEST_FUNC(sub_820D4448) {
  SBX_CAR_MODELS_FALLBACK(sub_820D4448)
  FileLoaded(g, At<CarModel>(ctx.r6.u32), ctx.r3.u32, ctx.r4.u32, false);
}

extern "C" GUEST_FUNC(sub_820D4C28) {
  SBX_CAR_MODELS_FALLBACK(sub_820D4C28)
  FileLoaded(g, At<CarModel>(ctx.r6.u32), ctx.r3.u32, ctx.r4.u32, true);
}

// SceneWheels::SetUp: r3 the second set's wheels, r4 the record.
extern "C" GUEST_FUNC(sub_820E6CA8) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);  // First: it sets where guest memory is.
  game::SceneWheelsSetUp(g, At<game::SceneWheels>(ctx.r3.u32), ctx.r4.u32);
}

// CarScene::SetUp: r4 the set-up record, r5 a word kept at +4996.
extern "C" GUEST_FUNC(sub_820C8B88) {
  SBX_CAR_MODELS_FALLBACK(sub_820C8B88)
  game::CarSceneSetUp(g, At<CarScene>(ctx.r3.u32), At<CarSceneRecord>(ctx.r4.u32), ctx.r5.u32);
}

// --- TGA reader ---

// TGA::CreateImage: r3 header out, r4 file size, r5 points at the file's
// address, r6 pixels out. Returns 1.
extern "C" GUEST_FUNC(sub_820ECC58) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECC58)
  CreateImage(g, At<TGAHeader>(ctx.r3.u32), ctx.r4.u32, *At<u32_be>(ctx.r5.u32),
              At<u32_be>(ctx.r6.u32));
  ctx.r3.u64 = 1;
}

// TGAReader::TGAReader: returns r3.
extern "C" GUEST_FUNC(sub_820EE9C8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EE9C8)
  TGAReader* reader = At<TGAReader>(ctx.r3.u32);
  InitReader(g, reader);
  ctx.r3.u64 = AddressOf(reader);
}

// TGAReader::Load: r4 file size, r5 file.
extern "C" GUEST_FUNC(sub_820EE8E8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EE8E8)
  ctx.r3.u64 = LoadReader(g, At<TGAReader>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// TGAReader::~TGAReader
extern "C" GUEST_FUNC(sub_820EE958) {
  SBX_CAR_MODELS_FALLBACK(sub_820EE958)
  FreeReader(g, At<TGAReader>(ctx.r3.u32));
}

// TGAImage::Free
extern "C" GUEST_FUNC(sub_820EEBC8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEBC8)
  ctx.r3.u64 = FreeImage(g, At<TGAImage>(ctx.r3.u32));
}

// TGAHeader::Clear and TGAImage::Clear: return r3.
extern "C" GUEST_FUNC(sub_820EEA30) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEA30)
  game::TgaClearHeader(At<TGAHeader>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820EEBA8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEBA8)
  ClearImage(At<TGAImage>(ctx.r3.u32));
}

// TGA::ParseHeader: r4 the file. Returns 0.
extern "C" GUEST_FUNC(sub_820EEA68) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEA68)
  ParseHeader(At<TGAHeader>(ctx.r3.u32), At<uint8_t>(ctx.r4.u32));
  ctx.r3.u64 = 0;
}

// TGA::Decode: r4 the file, r5 its parsed header.
extern "C" GUEST_FUNC(sub_820EEFD8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEFD8)
  ctx.r3.u64 = Decode(g, At<TGAImage>(ctx.r3.u32), ctx.r4.u32, At<TGAHeader>(ctx.r5.u32));
}

// TGA::RepeatPixel and CopyPixels: r4 the count, r5 and r6 the destination
// and source pointers' words.
extern "C" GUEST_FUNC(sub_820EEC18) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEC18)
  const uint32_t to_before = *At<u32_be>(ctx.r5.u32);
  const uint32_t from_before = *At<u32_be>(ctx.r6.u32);
  uint32_t to = to_before;
  uint32_t from = from_before;
  RepeatPixel(At<TGAImage>(ctx.r3.u32), ctx.r4.u32, to, from);
  // The words are read again after the copy, as the original does.
  *At<u32_be>(ctx.r6.u32) = *At<u32_be>(ctx.r6.u32) + (from - from_before);
  *At<u32_be>(ctx.r5.u32) = *At<u32_be>(ctx.r5.u32) + (to - to_before);
}

extern "C" GUEST_FUNC(sub_820EECC8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EECC8)
  const uint32_t to_before = *At<u32_be>(ctx.r5.u32);
  const uint32_t from_before = *At<u32_be>(ctx.r6.u32);
  uint32_t to = to_before;
  uint32_t from = from_before;
  CopyPixels(At<TGAImage>(ctx.r3.u32), ctx.r4.u32, to, from);
  // The words are read again after the copy, as the original does.
  *At<u32_be>(ctx.r6.u32) = *At<u32_be>(ctx.r6.u32) + (from - from_before);
  *At<u32_be>(ctx.r5.u32) = *At<u32_be>(ctx.r5.u32) + (to - to_before);
}

// TGA::DecodeRle: r4 the packets. Returns 0.
extern "C" GUEST_FUNC(sub_820EEF28) {
  SBX_CAR_MODELS_FALLBACK(sub_820EEF28)
  DecodeRle(At<TGAImage>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = 0;
}

// TGA::ToARGB: r4 pixels out.
extern "C" GUEST_FUNC(sub_820EED78) {
  SBX_CAR_MODELS_FALLBACK(sub_820EED78)
  ToARGB(g, At<TGAImage>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// --- Vinyl sheet software rasterizer ---

// SoftRaster::SampleTexel: f1-f2 the texel coordinates.
extern "C" GUEST_FUNC(sub_820ECED8) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECED8)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = SampleTexel(*At<RasterImage>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64);
}

// SoftRaster::BlendPixel: r4 points at the canvas address, r5 region, r6-r7
// pixel, r8 texel.
extern "C" GUEST_FUNC(sub_820ED0D0) {
  SBX_CAR_MODELS_FALLBACK(sub_820ED0D0)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = BlendPixel(*At<RasterImage>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32),
                          *At<RasterRegion>(ctx.r5.u32), ctx.r6.s32, ctx.r7.s32,
                          At<guest::f32_be>(ctx.r8.u32));
}

// Vinyl::DecalCorner: r3 out, r4 corner, r5 center, r6 scale, r8 offset,
// f1 angle.
extern "C" GUEST_FUNC(sub_820ECE20) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECE20)
  ctx.fpscr.disableFlushMode();
  DecalCorner(g, At<DecalPoint>(ctx.r3.u32), *At<DecalPoint>(ctx.r4.u32),
              *At<DecalPoint>(ctx.r5.u32), *At<DecalPoint>(ctx.r6.u32),
              *At<DecalPoint>(ctx.r8.u32), ctx.f1.f64);
}

// SoftRaster::DrawSpan: r3 points at the canvas address, r4 region, r5-r6
// ends, r7 row, r8-r9 end texels, r10 image, caller's stack +84 flags.
extern "C" GUEST_FUNC(sub_820EDC70) {
  SBX_CAR_MODELS_FALLBACK(sub_820EDC70)
  ctx.fpscr.disableFlushMode();
  DrawSpan(*At<u32_be>(ctx.r3.u32), *At<RasterRegion>(ctx.r4.u32), ctx.r5.s32, ctx.r6.s32,
           ctx.r7.s32, *At<RasterTexel>(ctx.r8.u32), *At<RasterTexel>(ctx.r9.u32),
           *At<RasterImage>(ctx.r10.u32), *At<u32_be>(ctx.r1.u32 + 84));
}

// SoftRaster::DrawTriangle: r3 points at the canvas address, r4 region,
// r5 positions, r6 texels (16 bytes apart), r7 image, r8 flags.
extern "C" GUEST_FUNC(sub_820EDF38) {
  SBX_CAR_MODELS_FALLBACK(sub_820EDF38)
  ctx.fpscr.disableFlushMode();
  DrawTriangle(*At<u32_be>(ctx.r3.u32), *At<RasterRegion>(ctx.r4.u32),
               At<RasterVertex>(ctx.r5.u32), At<RasterTexel>(ctx.r6.u32),
               *At<RasterImage>(ctx.r7.u32), ctx.r8.u32);
}

// Vinyl::DrawDecal: r3 region, r4 mirrored, r5-r7 TGA header by value, r8
// offset, f1 angle; stack arguments in DrawDecalArguments.
extern "C" GUEST_FUNC(sub_820EE4A8) {
  SBX_CAR_MODELS_FALLBACK(sub_820EE4A8)
  ctx.fpscr.disableFlushMode();
  TGAHeader header;
  auto* words = reinterpret_cast<be<uint64_t>*>(&header);
  words[0] = ctx.r5.u64;
  words[1] = ctx.r6.u64;
  *reinterpret_cast<u32_be*>(&words[2]) = uint32_t(ctx.r7.u64 >> 32);
  DecalPoint place;
  *reinterpret_cast<be<uint64_t>*>(&place) = ctx.r8.u64;
  const uint32_t caller = ctx.r1.u32;
  DrawDecal(g, ctx.r3.u32, ctx.r4.u32 != 0, header, place, ctx.f1.f64,
            *At<DrawDecalArguments>(caller));
}

// Vinyl::DrawDecals: returns 1.
extern "C" GUEST_FUNC(sub_820D3D18) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);  // First: it sets where guest memory is.
  CarModel* model = At<CarModel>(ctx.r3.u32);
  VinylDrawDecals(g, model);
  ctx.r3.u64 = 1;
}

// Vinyl::Compress: r3-r4 size, r5-r6 point at the sheet's header and data
// addresses; r7-r8 not read.
extern "C" GUEST_FUNC(sub_820ECCC8) {
  SBX_CAR_MODELS_FALLBACK(sub_820ECCC8)
  ctx.r3.u64 = CompressSheet(g, ctx.r3.u32, ctx.r4.u32, At<u32_be>(ctx.r5.u32),
                             At<u32_be>(ctx.r6.u32));
}

// --- License plate ---

// CarModel::MakePlate: r3-r6 texture outs; the 11 words by value: W0-W7 in
// r7-r10, two per register with the first in the high word, W8-W10 at the
// caller's stack +80.
extern "C" GUEST_FUNC(sub_820ED308) {
  SBX_CAR_MODELS_FALLBACK(sub_820ED308)
  const u32_be* stack = At<u32_be>(ctx.r1.u32 + 80);
  const uint64_t pairs[4] = {ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  int32_t w[11];
  for (int i = 0; i < 4; i++) {
    w[2 * i] = int32_t(uint32_t(pairs[i] >> 32));
    w[2 * i + 1] = int32_t(uint32_t(pairs[i]));
  }
  w[8] = int32_t(uint32_t(stack[0]));
  w[9] = int32_t(uint32_t(stack[1]));
  w[10] = int32_t(uint32_t(stack[2]));
  const PlateWords words{w[0], w[1], w[2], {w[3], w[4], w[5]}, {w[6], w[7]},
                         w[8], {w[9], w[10]}};
  MakePlate(g, At<u32_be>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), At<u32_be>(ctx.r5.u32),
            At<u32_be>(ctx.r6.u32), words);
}

// PlateImage: r4 kind, r5 index, r6 header out, r7 pixels out. Returns r6.
extern "C" GUEST_FUNC(sub_820C4BD0) {
  SBX_CAR_MODELS_FALLBACK(sub_820C4BD0)
  ctx.r3.u64 = PlateImage(g, At<CarScene>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                          At<u32_be>(ctx.r7.u32));
}

// CopyRect: r3 target, r4 (x, y), r5 (width, height), r6 high word the
// target pitch, r8 source, r9 (x, y), caller's stack +96 the source pitch.
// Pairs have the first in the high word.
extern "C" GUEST_FUNC(sub_820ED268) {
  SBX_CAR_MODELS_FALLBACK(sub_820ED268)
  auto high = [](const PPCRegister& r) { return uint32_t(r.u64 >> 32); };
  PixelRect to{ctx.r3.u32, high(ctx.r4), ctx.r4.u32, high(ctx.r6)};
  PixelRect from{ctx.r8.u32, high(ctx.r9), ctx.r9.u32, *At<u32_be>(ctx.r1.u32 + 96)};
  CopyRect(g, to, from, high(ctx.r5), ctx.r5.s32);
}

// sub_820D3998's split-off case: 178.
extern "C" GUEST_FUNC(sub_820D39CC) {
  SBX_CAR_MODELS_FALLBACK(sub_820D39CC)
  ctx.r3.u64 = 178;
}

// sub_820D3620's split-off case (the 640-wide one): r4 and r5 get
// (640 - 586) / 3 - 36.
extern "C" GUEST_FUNC(sub_820D365C) {
  SBX_CAR_MODELS_FALLBACK(sub_820D365C)
  constexpr int32_t kOffset = (640 - 586) / 3 - 36;
  *At<guest::i32_be>(ctx.r4.u32) = kOffset;
  *At<guest::i32_be>(ctx.r5.u32) = kOffset;
}

// --- The wheels' default and part picks (wrapped: src/hooks/cut_car_wheels.cpp) ---

namespace game {

// Wheels::BlockDefault (sub_820D3620): the front and rear wheel numbers of a
// model block's fixed wheels, from each block's wheel part (the game's switch
// over blocks 18 to 44; any other block gets part -1).
void WheelsBlockDefault(int32_t block, i32_be* front, i32_be* rear) {
  constexpr int32_t kFirstBlock = 18;
  constexpr int16_t kBlockParts[27][2] = {
      {640, 640}, {694, 694}, {694, 694}, {694, 694}, {694, 694}, {748, 748}, {742, 742},
      {733, 733}, {820, 820}, {769, 769}, {877, 877}, {754, 754}, {766, 766}, {742, 742},
      {814, 814}, {811, 811}, {706, 706}, {640, 640}, {739, 739}, {862, 862}, {778, 727},
      {832, 832}, {883, 883}, {718, 718}, {706, 706}, {850, 850}, {853, 853},
  };
  int32_t front_part = -1;
  int32_t rear_part = -1;
  if (uint32_t(block - kFirstBlock) < 27) {
    front_part = kBlockParts[block - kFirstBlock][0];
    rear_part = kBlockParts[block - kFirstBlock][1];
  }
  // A wheel's part is 694 + 3 * (wheel + 36) in the parts' numbering.
  *front = (front_part - 586) / 3 - 36;
  *rear = (rear_part - 586) / 3 - 36;
}

// The car's model block (its car model's record) for its wheel files: an
// addon car's base block.
int32_t WheelsBlock(Wheels* wheels) {
  return int32_t(ModelAssetBlock(uint32_t(wheels->head.car_model->record.unknown_0)));
}

// Wheels::PickSetA (sub_820D8860): each end's wheel texture (slot 1952's
// asset) and set a's wheel part (587 + 3i, slot 976's asset) from its wheel
// number; a stock wheel (-1) is the model block's own up to block 19, else
// wheel 0 (AD00).
void WheelsPickSetA(Wheels* wheels) {
  const int32_t block = WheelsBlock(wheels);
  const int32_t numbers[2] = {wheels->record.unknown_16.unknown_0,
                              wheels->record.unknown_32.unknown_0};
  for (int end = 0; end < 2; end++) {
    u32_be& part = wheels->loads.slots_976[end].unknown_0;
    u32_be& texture = wheels->loads.slots_1952[end].unknown_0;
    uint32_t addon_a = 0, addon_b = 0, addon_texture = 0;
    if (game::part_catalog::WheelFiles(numbers[end], addon_texture, addon_a, addon_b)) {
      part = addon_a;  // an addon wheel's own files (game/part_catalog.h)
      texture = addon_texture;
    } else if (numbers[end] != -1) {
      part = numbers[end] * 3 + 695;
      texture = numbers[end] * 3 + 694;
    } else if (block <= 19) {
      part = block * 3 + 587;
      texture = block * 3 + 586;
    } else {
      part = 695;
      texture = 694;
    }
  }
}

// Wheels::PickSetB (sub_820D8900): the same with set b's wheel part (588 +
// 3i). A traffic car (kind 3) takes wheel 20 plus its traffic record's first
// word at both ends.
void WheelsPickSetB(Wheels* wheels) {
  constexpr uint32_t kTrafficKind = 3;
  if (wheels->record.unknown_0 == kTrafficKind) {
    const int32_t wheel = int32_t(*At<u32_be>(wheels->traffic_record)) + 20;
    for (int end = 0; end < 2; end++) {
      wheels->loads.slots_976[end].unknown_0 = (wheel + 196) * 3;
      wheels->loads.slots_1952[end].unknown_0 = wheel * 3 + 586;
    }
    return;
  }
  const int32_t block = WheelsBlock(wheels);
  const int32_t numbers[2] = {wheels->record.unknown_16.unknown_0,
                              wheels->record.unknown_32.unknown_0};
  for (int end = 0; end < 2; end++) {
    u32_be& part = wheels->loads.slots_976[end].unknown_0;
    u32_be& texture = wheels->loads.slots_1952[end].unknown_0;
    uint32_t addon_a = 0, addon_b = 0, addon_texture = 0;
    if (game::part_catalog::WheelFiles(numbers[end], addon_texture, addon_a, addon_b)) {
      part = addon_b;
      texture = addon_texture;
    } else if (numbers[end] != -1) {
      part = (numbers[end] + 232) * 3;
      texture = numbers[end] * 3 + 694;
    } else if (block <= 19) {
      part = (block + 196) * 3;
      texture = block * 3 + 586;
    } else {
      part = 696;
      texture = 694;
    }
  }
}

}  // namespace game
