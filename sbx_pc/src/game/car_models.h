// Car model loads for the first set's objects (scene_loads.h), and the TGA
// reader for decals.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/scene_loads.h"
#include "game/std_types.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// --- First-set car object loads ---

// What the accessories' load (vtable slot 1) returns.
struct InteriorAccessoryLoad {
  uint8_t unknown_0[808];
  u32_be unknown_808;  // Cleared by Interior::Load for set a.
};
GUEST_OFFSET(InteriorAccessoryLoad, unknown_808, 808);

// A tire choice: rim (inches; -1 in a wheels record: the car's stock tire),
// width (millimeters) and aspect ratio (percent).
struct TireSpec {
  i32_be rim;
  guest::f32_be width;
  guest::f32_be aspect_ratio;
};
GUEST_SIZE(TireSpec, 12);

// A car's stock tires (CarTires: by model block, the traffic cars' after
// them; game/table_refs.h).
struct CarTires {
  TireSpec front;
  TireSpec rear;
};
GUEST_SIZE(CarTires, 24);

// A car's stock wheels (CarWheels: by model block, the traffic cars' after
// them; game/table_refs.h): its rim size first.
struct WheelDefaults {
  i32_be rim;
  u32_be unknown_4[2];
  u32_be caliper_texture;
  u32_be unknown_16[2];
  guest::f32_be unknown_24[2];
  u32_be unknown_32[2];
  u32_be aftermarket_tires;
};
GUEST_SIZE(WheelDefaults, 44);

// --- TGA reader ---

// Aligned; +3 and +9 are never written.
struct TGAHeader {
  uint8_t id_length;
  uint8_t color_map_type;
  uint8_t image_type;
  uint8_t pad_3;
  u16_be color_map_first;
  u16_be color_map_length;
  uint8_t color_map_depth;
  uint8_t pad_9;
  u16_be x_origin;
  u16_be y_origin;
  u16_be width;
  u16_be height;
  uint8_t bits_per_pixel;
  uint8_t descriptor;
};
GUEST_SIZE(TGAHeader, 20);
GUEST_OFFSET(TGAHeader, width, 14);
GUEST_OFFSET(TGAHeader, bits_per_pixel, 18);

// Pixels are in the file's order.
struct TGAImage {
  u32_be unknown_0;
  u32_be file;
  ptr<TGAHeader> header;
  u32_be pixels;
  u32_be size;
  u32_be width;
  u32_be height;
};
GUEST_SIZE(TGAImage, 28);
GUEST_OFFSET(TGAImage, pixels, 12);

struct TGAReader {
  String name;
  u32_be file_size;
  u32_be file;  // Freed with the reader.
  TGAHeader header;
  TGAImage image;
};
GUEST_OFFSET(TGAReader, file, 32);
GUEST_OFFSET(TGAReader, header, 36);
GUEST_OFFSET(TGAReader, image, 56);
GUEST_SIZE(TGAReader, 84);

// --- car_models.cpp ---

using guest::Guest;

struct SceneWheels;

// The plate's choices: the record's part order, 11 words passed by value.
struct PlateWords {
  int32_t image_set;    // W0: which of each kind's images.
  int32_t kana;         // W1: slot 1's character, through the kana cells.
  int32_t region;       // W2: slot 5's cell (six a row).
  int32_t small[3];     // W3-W5: slots 2-4 (12 for none).
  int32_t digits_a[2];  // W6, W7: slots 6, 7.
  int32_t separator;    // W8: slot 8 drawn unless 12.
  int32_t digits_b[2];  // W9, W10: slots 9, 10.

  static PlateWords Of(const u32_be (&part_order)[11]) {
    int32_t w[11];
    for (int i = 0; i < 11; i++) {
      w[i] = int32_t(uint32_t(part_order[i]));
    }
    return {w[0], w[1], w[2], {w[3], w[4], w[5]}, {w[6], w[7]}, w[8], {w[9], w[10]}};
  }
};

void LoadSlotReset(LoadSlot* slot);
uint32_t LoadSlotLoad(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context, uint32_t callback);
uint32_t LoadSlotLoadShared(Guest& g, LoadSlot* slot, uint32_t id, uint32_t context,
                            uint32_t callback);
uint32_t LoadSlotReleaseBuffer(Guest& g, LoadSlot* slot);
void DeferRelease(ScenePoolSet* set, const TexturePair& textures);
void TextureCreate(Guest& g, uint32_t format, uint32_t width, uint32_t height, u32_be* header_out,
                   u32_be* data_out);
void CarModelRelease(Guest& g, CarModel* model);
void CarModelReloadDecals(Guest& g, CarModel* model);
void CarModelMakePlate(Guest& g, u32_be* header_a, u32_be* data_a, u32_be* header_b,
                       u32_be* data_b, const PlateWords& words);
void CockpitSetVinylTextures(Guest& g, CockpitObject* cockpit);
void SceneWheelsSetUp(Guest& g, SceneWheels* wheels, uint32_t setup);
uint32_t TextureFree(guest::Guest& g, u32_be* header, u32_be* data);
void TgaCreateImage(guest::Guest& g, TGAHeader* header_out, uint32_t size, uint32_t file,
                    u32_be* pixels_out);
// TGAHeader::Clear (sub_820EEA30) and CarScene::SetUp (sub_820C8B88: `word`
// kept at +4996).
void TgaClearHeader(TGAHeader* header);
struct CarScene;
struct CarSceneRecord;
void CarSceneSetUp(guest::Guest& g, CarScene* scene, const CarSceneRecord* record, uint32_t word);

// Wheels::BlockDefault (sub_820D3620): a model block's front and rear wheel
// numbers. Wheels::PickSetA and PickSetB (sub_820D8860, sub_820D8900). From
// the cut car wheels' wrappers.
void WheelsBlockDefault(int32_t block, guest::i32_be* front, guest::i32_be* rear);
void WheelsPickSetA(Wheels* wheels);
void WheelsPickSetB(Wheels* wheels);

}  // namespace game
