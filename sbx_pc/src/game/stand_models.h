// The garage stand: the stage the front end's screens show a car on.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/scene_models.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// A model block's garage camera presets (GarageCameraPresets;
// game/table_refs.h): an index into the loaded presets per stage command.
struct GarageCameraPresetList {
  static constexpr uint32_t kCommands = 290;
  u32_be presets[kCommands];
};
GUEST_SIZE(GarageCameraPresetList, 1160);

// The shown car's sizes are used by the stand's camera, floor and wheels.
// The garage stage's camera (stage +112): orbits `position` at `distance`, turned by
// pitch and yaw in radians. GarageCamera::Update (camera_modes.cpp).
struct GarageCamera {
  u32_be shown;  // 0: the stage isn't stepped (GarageStage::Step).
  uint8_t unknown_4[12];
  Vector eye;     // The eye before it's turned and placed (its w kept).
  Vector target;  // The target before it's placed.
  Vector eye_offset;  // eye - target (GarageCamera::Reset).
  Vector unknown_64;
  Vector unknown_80;
  f32_be unknown_96;
  f32_be pitch;
  f32_be unknown_104;
  f32_be zoom;  // 640 / tan(field of view), worked out each update.
  Vector rotation[4];  // Rows; the identity after Reset.
  f32_be yaw;
  f32_be distance;
  uint8_t unknown_184[8];
  Vector orientation;  // A quaternion from three angles (sub_8217A170).
  uint8_t unknown_208[16];
  f32_be field_of_view;  // Degrees.
  uint8_t unknown_228[12];
  f32_be unknown_240;
  f32_be unknown_244;
  f32_be roll;
  f32_be unknown_252;
  Vector position;  // Where it orbits (x, y, z).
  u32_be mode;  // 2: only command 20 is taken (GarageStage::CameraCommand).
  uint8_t unknown_276[16];
  // The presets: an index per car model block (290 each) into the loaded presets
  // (GarageCamera::Init sets the stock table; the reads go through its ref).
  u32_be preset_table;
  u32_be presets[1024];
  u32_be preset_count;
};
GUEST_OFFSET(GarageCamera, eye, 16);
GUEST_OFFSET(GarageCamera, eye_offset, 48);
GUEST_OFFSET(GarageCamera, pitch, 100);
GUEST_OFFSET(GarageCamera, rotation, 112);
GUEST_OFFSET(GarageCamera, orientation, 192);
GUEST_OFFSET(GarageCamera, unknown_240, 240);
GUEST_OFFSET(GarageCamera, zoom, 108);
GUEST_OFFSET(GarageCamera, yaw, 176);
GUEST_OFFSET(GarageCamera, field_of_view, 224);
GUEST_OFFSET(GarageCamera, roll, 248);
GUEST_OFFSET(GarageCamera, position, 256);
GUEST_OFFSET(GarageCamera, mode, 272);
GUEST_OFFSET(GarageCamera, preset_table, 292);
GUEST_OFFSET(GarageCamera, preset_count, 4392);
GUEST_SIZE(GarageCamera, 4396);

// The stand's lights (GarageLights::SetMode): 66 colors and an ambient one,
// each red, green, blue, alpha.
struct GarageLights {
  static constexpr int kColors = 66;

  uint8_t unknown_0[16];
  f32_be colors[kColors][4];
  f32_be ambient[4];
};
GUEST_OFFSET(GarageLights, colors, 16);
GUEST_OFFSET(GarageLights, ambient, 1072);
GUEST_SIZE(GarageLights, 1088);

// The stand car's pose (GarageStage::ResetPose): its bonnet's and doors'
// openings and its angles.
struct GaragePose {
  f32_be lid;  // The bonnet's opening, 0 to the car's most (GarageAnims Open and Close).
  uint8_t unknown_4[12];
  Vector doors;  // y the doors' opening, z a folding door's second stage.
  Vector unknown_32;
  // A camera preset's last vector (GarageStage::SetCameraPreset); y turned by
  // the stand's commands 9, 10 and GarageAnims Turn, z by 11, 12 (within pi).
  Vector angles;
  u32_be doors_folding;  // A folding door's second stage is running.
};
GUEST_OFFSET(GaragePose, doors, 16);
GUEST_OFFSET(GaragePose, angles, 48);
GUEST_OFFSET(GaragePose, doors_folding, 64);
GUEST_SIZE(GaragePose, 68);

// One of the stand's animations (GarageStage::Command adds them,
// GarageAnims::Step runs them a pass each).
struct GarageAnim {
  enum Kind : int32_t {
    kTurn = 0,         // The pose's angles.y back to 0.
    kKeepOne = 1,      // Not kept: Add keeps the first animation that isn't a turn.
    kOpenLid = 2,
    kCloseLid = 3,
    kOpenDoors = 4,
    kCloseDoors = 5,
    kCameraTurn = 6,   // The camera's yaw to 360 (step worked out by Add).
    kCameraTurn7 = 7,
  };

  i32_be kind;
  f32_be passes;  // The animation's length in passes.
  u32_be keep;    // Turn: kept running at 0.
  u32_be target;  // The stage's pose, or its camera (kinds 6, 7).
  u32_be model_index;  // The stage's scene model.
  u32_be done;
  f32_be step;  // Kind 6's.
};
GUEST_SIZE(GarageAnim, 28);

struct GarageAnims {
  static constexpr uint32_t kMost = 16;

  GarageAnim anims[kMost];
  u32_be count;
};
GUEST_SIZE(GarageAnims, 452);

struct GarageStage {
  u32_be unknown_0;  // GarageStage::Init's argument.
  i32_be next_model_block;  // The model block to load (CarModels::BlockOf), or -1.
  u32_be model_index;       // The scene model's index in the car scene's pool 7.
  f32_be unknown_12;
  u32_be has_model;  // Set once the model was made; released before the next.
  uint8_t unknown_20[12];
  GaragePose pose;
  uint8_t unknown_100[12];
  GarageCamera camera;
  uint8_t unknown_4508[4];
  GarageLights lights;  // GarageLights::Init sets up 1,536 bytes from here.
  GarageAnims anims;
  u32_be reflection;  // The floor reflection on (Step draws the mirrored car); cleared by the car list's and type 8's stands.
  u32_be draw_word;  // GarageStage::MakeModel's flag (0 or 1), also the model's +4296.
  u32_be dark;       // GarageStage::SetDark's: the lights in their dark mode.
  u32_be unknown_6064[6];
  i32_be pending_camera_preset;  // Taken once the camera shows; -1 for none.
  u32_be plates;  // GarageStage::SetPlates' word.
  // From the car data (front, rear): its +1736 and +1756, then each axle
  // record's +52, +208 and +212.
  f32_be heights[2];
  f32_be axle_heights[2];
  f32_be axle_angles[2];
  f32_be axle_values_212[2];
  f32_be angle_offsets[2];       // sin(axle angle in degrees) x axle height.
  f32_be height_differences[2];  // axle_heights - heights.
  f32_be mid_height_pitch[2];  // PoseCar's: the axles' mid height, then the pitch.
  f32_be dimensions[3];  // The car data's +4, +8, +12 (probably the wheelbase and tracks).
  uint8_t unknown_6164[12];
  // Front, rear. Refitted by GarageStage::FitAxles and FitCar.
  Vector axle_positions[2];
};
GUEST_OFFSET(GarageStage, next_model_block, 4);
GUEST_OFFSET(GarageStage, model_index, 8);
GUEST_OFFSET(GarageStage, has_model, 16);
GUEST_OFFSET(GarageStage, pose, 32);
GUEST_OFFSET(GarageStage, anims, 5600);
GUEST_OFFSET(GarageStage, camera, 112);
GUEST_OFFSET(GarageStage, lights, 4512);
GUEST_OFFSET(GarageStage, draw_word, 6056);
GUEST_OFFSET(GarageStage, dark, 6060);
GUEST_OFFSET(GarageStage, pending_camera_preset, 6088);
GUEST_OFFSET(GarageStage, plates, 6092);
GUEST_OFFSET(GarageStage, heights, 6096);
GUEST_OFFSET(GarageStage, axle_angles, 6112);
GUEST_OFFSET(GarageStage, angle_offsets, 6128);
GUEST_OFFSET(GarageStage, height_differences, 6136);
GUEST_OFFSET(GarageStage, dimensions, 6152);
GUEST_OFFSET(GarageStage, axle_positions, 6176);

// The r3 of every GarageStage function.
struct GarageStageHolder {
  ptr<GarageStage> stage;
};

// The stand's screens' shared state, at [kStandScreens].
struct StandScreens {
  ptr<GarageStageHolder> holder;
  ptr<GarageStageHolder> other_holders[2];  // The other two stands' slots (StandScene::Release).
  u32_be tearing_down;     // StandScene::PollTeardown's: the scene's teardown started.
  i32_be teardown_frames;  // Its frames left (10 to start).
  u32_be unknown_20;  // Set to 1 when the stage's model is made.
};
GUEST_OFFSET(StandScreens, tearing_down, 12);
GUEST_OFFSET(StandScreens, unknown_20, 20);

constexpr uint32_t kStandScreens = 0x826C7E88;  // Holds the StandScreens' address.

// GarageCamera::Update (sub_82179EE8) and GarageStage::SetCameraPreset
// (sub_8217B198; `preset` a stage command minus 14), in camera_modes.cpp.
void UpdateGarageCamera(guest::Guest& g, GarageCamera* camera);
void SetGarageCameraPreset(guest::Guest& g, GarageStage* stage, int32_t preset,
                           uint32_t scene_model);

// GarageStage::Step (sub_8217DD48; wrapped by subtick): `turn` turns the car
// a step.
void GarageStageStep(guest::Guest& g, GarageStageHolder* holder, bool turn);

// An aero set's part levels for a model block (AeroSets: two rows a block, the
// set's; game/table_refs.h): -1 keeps the car's own.
struct AeroSetEntry {
  i32_be words[6];
};
GUEST_SIZE(AeroSetEntry, 24);

// A model block's garage stage opening limits (CarOpenings, blocks 0-17;
// writable; game/table_refs.h).
struct CarOpenings {
  f32_be lid;
  uint8_t unknown_4[16];
  f32_be door;
  uint8_t unknown_24[12];
  f32_be fold_first;   // A folding door's first stage.
  f32_be fold_second;  // And its second.
  uint8_t unknown_44[4];
};
GUEST_OFFSET(CarOpenings, door, 20);
GUEST_OFFSET(CarOpenings, fold_first, 36);
GUEST_SIZE(CarOpenings, 48);

}  // namespace game
