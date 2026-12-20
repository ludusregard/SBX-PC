// Race overlay objects: sprites, tire smoke, particles and sparks.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// The base of every overlay. Slots: 0 the destructor, 3 Reset, 4 Update, 6
// Init, 7 Record.
struct Overlay {
  static constexpr uint32_t kVtable = 0x82008568;

  u32_be vtable;
  uint8_t unknown_4[100];
};
GUEST_SIZE(Overlay, 104);

struct OverlaySlots {
  static constexpr uint32_t kDestructor = 0;
  static constexpr uint32_t kReset = 3;
  static constexpr uint32_t kUpdate = 4;
  static constexpr uint32_t kInit = 6;
  static constexpr uint32_t kRecord = 7;
};

// What an overlay's Init reads.
struct OverlaySetUp {
  u32_be unknown_0;  // Smoke's +116.
  u32_be smoke_table;  // The smoke's parameter table.
  u32_be table;  // The others' parameter table.
};
GUEST_OFFSET(OverlaySetUp, table, 8);

// Shared by Marker, LightSprite and ModelSprite at different offsets. Reset
// sets every point to (0, 0, 0, 1) and the flags to 0, 0, 0, 1.
struct SpriteState {
  Vector points[5];
  u32_be flags[4];
  u32_be unknown_96;
  f32_be unknown_100;
  f32_be unknown_104;
  u32_be unknown_108;
  u32_be unknown_112;
  u32_be unknown_116;
};
GUEST_SIZE(SpriteState, 120);
GUEST_OFFSET(SpriteState, flags, 80);

// The marker above an opponent's car.
struct Marker {
  static constexpr uint32_t kVtable = 0x820086EC;

  static constexpr int kTextures = 4;

  Overlay overlay;
  u32_be textures[kTextures];  // Addresses of consecutive table entries.
  u32_be table;
  uint8_t unknown_124[4];
  SpriteState state;
  uint8_t unknown_248[8];
  u32_be unknown_256;
  uint8_t unknown_260[12];
  Vector camera_position;  // Set by Marker::SetCameraPosition.
  u32_be at_zero_distance;  // Marker::Set's distance was 0.
  uint8_t unknown_292[12];
};
GUEST_SIZE(Marker, 304);

// What a marker's table entry holds.
struct MarkerParameters {
  u32_be unknown_0;
  f32_be alpha;  // At distance 0.
  f32_be unknown_8;
};
GUEST_OFFSET(Marker, table, 120);
GUEST_OFFSET(Marker, state, 128);
GUEST_OFFSET(Marker, camera_position, 272);
GUEST_OFFSET(Marker, unknown_256, 256);
GUEST_OFFSET(Marker, at_zero_distance, 288);

// A light sprite's table entry.
struct LightParameters {
  u32_be life;  // Ticks.
  f32_be unknown_4;  // LightSprite::Show's unknown_100.
  f32_be alpha;
  u32_be fade_ticks;  // It fades out over its last ones.
};
GUEST_OFFSET(LightParameters, fade_ticks, 12);

struct LightSprite {
  static constexpr uint32_t kVtable = 0x820083D4;

  static constexpr int kTextures = 9;

  Overlay overlay;
  u32_be textures[kTextures];
  u32_be table;
  SpriteState state;
  uint8_t unknown_264[8];
  Vector unknown_272;
};
GUEST_OFFSET(LightSprite, table, 140);
GUEST_OFFSET(LightSprite, state, 144);
GUEST_OFFSET(LightSprite, unknown_272, 272);
GUEST_SIZE(LightSprite, 288);

// A sprite shown at one of nine positions around a car. Its state's
// unknown_112 is the kind (1-8: what Update and Record do; 0 hidden), and its
// unknown_116 a variant drawn at random.
struct ModelSprite {
  static constexpr uint32_t kVtable = 0x82008478;

  static constexpr int kTextures = 25;
  static constexpr int kPoints = 10;

  Overlay overlay;
  f32_be unknown_104;  // Init's count, as a float.
  u32_be textures[kTextures];
  u32_be table;
  uint8_t unknown_212[12];
  SpriteState state;
  i32_be position_index;  // Which of the car's nine positions it shows at.
  u32_be texture_index;  // In textures: Record's quads. Show sets 0-3 by the kind.
  u32_be twinkle_lit;  // The twinkle is drawn while set. Show sets 1; the twinkle (kinds 3-5) sets it 1 one tick in 7.
  i32_be twinkle_ticks;  // Kinds 3-5: ticks since shown.
  i32_be twinkle_variant;  // Kinds 3-5: 0-3 at random each tick.
  i32_be twinkle_texture;  // Kinds 3-5: the twinkle's texture index, 3-24 at random each tick.
  Vector unknown_368;
  Vector facing;  // Show's direction.
  u32_be view;  // The view Record last drew it in.
  i32_be racer_id;  // -1 none.
  i32_be car_kind;  // OverlayView::CarSpriteKind.
  uint8_t unknown_412[4];
  // Kinds 1 and 2: four bits' positions, then their velocities (x, y, z).
  // Kind 8: a rising trail of the sprite's last positions.
  Vector points[kPoints];
};
GUEST_OFFSET(ModelSprite, textures, 108);
GUEST_OFFSET(ModelSprite, table, 208);
GUEST_OFFSET(ModelSprite, state, 224);
GUEST_OFFSET(ModelSprite, position_index, 344);
GUEST_OFFSET(ModelSprite, twinkle_ticks, 356);
GUEST_OFFSET(ModelSprite, twinkle_texture, 364);
GUEST_OFFSET(ModelSprite, unknown_368, 368);
GUEST_OFFSET(ModelSprite, facing, 384);
GUEST_OFFSET(ModelSprite, view, 400);
GUEST_OFFSET(ModelSprite, racer_id, 404);
GUEST_OFFSET(ModelSprite, car_kind, 408);
GUEST_OFFSET(ModelSprite, points, 416);

// A model sprite's table entry: life, then a pair for each
// kind (the default, kinds 1/4, 2, 3, 5/6, 7, 8).
struct ModelSpriteParameters {
  i32_be life;
  struct {
    f32_be unknown_0;  // Into the state's unknown_100.
    f32_be alpha;
  } kinds[7];
};
GUEST_SIZE(ModelSpriteParameters, 60);
GUEST_SIZE(ModelSprite, 576);

struct Particle {
  Vector position;
  Vector velocity;  // Added to the position each tick.
  u32_be unknown_32;  // Emit's: 0 to 2 at random.
  u32_be unknown_36;  // Emit's: 0 to 3 at random.
  u32_be visible;  // Smoke: 0 inside the smoke's region.
  uint8_t unknown_44[4];
};
GUEST_SIZE(Particle, 48);

// What Smoke::SetFrame copies into each emitter.
struct SmokeFrame {
  Matrix matrix;
  Vector point;
  f32_be unknown_80;
};
GUEST_OFFSET(SmokeFrame, unknown_80, 80);

// What Smoke::Emit is given: the frame, then the wheel's radius.
struct SmokePuff {
  SmokeFrame frame;
  f32_be radius;
};
GUEST_OFFSET(SmokePuff, radius, 84);

// One puff of a wheel's smoke.
struct SmokeEmitter {
  // [3]: where the puff starts (the frame's point); [4]: the smoke's
  // velocity word when it was emitted (Smoke::SetVelocity's).
  Vector points_0[5];
  u32_be flags[4];  // A color; [3]: the alpha as an integer.
  u32_be unknown_96;  // Emit's r8; Update sets it once a tick has passed.
  f32_be size;  // start_size, growing by growth x start_size over its life.
  f32_be alpha;
  i32_be life;  // Ticks left.
  f32_be amount;  // Emit's count of puffs.
  f32_be growth;
  f32_be max_alpha;
  f32_be start_size;
  i32_be particle_count;
  uint8_t unknown_132[12];
  Matrix frame;  // Smoke::SetFrame's.
  Vector frame_point;
  f32_be unknown_224;
  f32_be unknown_228;
  uint8_t unknown_232[8];
  Particle particles[10];
};
GUEST_SIZE(SmokeEmitter, 720);
GUEST_OFFSET(SmokeEmitter, flags, 80);
GUEST_OFFSET(SmokeEmitter, life, 108);
GUEST_OFFSET(SmokeEmitter, start_size, 124);
GUEST_OFFSET(SmokeEmitter, particle_count, 128);
GUEST_OFFSET(SmokeEmitter, frame, 144);
GUEST_OFFSET(SmokeEmitter, unknown_224, 224);
GUEST_OFFSET(SmokeEmitter, particles, 240);

struct Smoke {
  static constexpr uint32_t kVtable = 0x8200868C;

  Overlay overlay;
  i32_be capacity;
  u32_be textures;
  u32_be table;
  u32_be unknown_116;
  uint8_t unknown_120[8];
  SmokeEmitter emitters[45];
  i32_be head;  // The oldest puff's index.
  i32_be tail;  // Where the next puff goes.
  i32_be count;
  uint8_t unknown_32540[4];
  Vector velocity;  // Set by Smoke::SetVelocity.
  Vector unknown_32560;
  Vector unknown_32576;
  // Set by Smoke::SetRegion.
  Vector region_b;
  Vector region_a;
  u32_be region_kind;
  uint8_t unknown_32628[12];
};
GUEST_SIZE(Smoke, 32640);
GUEST_OFFSET(Smoke, unknown_116, 116);
GUEST_OFFSET(Smoke, emitters, 128);
GUEST_OFFSET(Smoke, head, 32528);
GUEST_OFFSET(Smoke, count, 32536);
GUEST_OFFSET(Smoke, unknown_32560, 32560);
GUEST_OFFSET(Smoke, velocity, 32544);
GUEST_OFFSET(Smoke, region_b, 32592);
GUEST_OFFSET(Smoke, region_kind, 32624);

// SpriteState as ParticlesB uses it: unknown_100 the size, unknown_104 the
// alpha, unknown_108 the life, unknown_112 the largest alpha (a float),
// unknown_116 the particle count.
struct ParticleSlot {
  SpriteState state;
  uint8_t unknown_120[8];
  Particle particle;
};
GUEST_SIZE(ParticleSlot, 176);

struct ParticlesB {
  static constexpr uint32_t kVtable = 0x820086B8;

  Overlay overlay;
  i32_be capacity;
  u32_be textures;
  u32_be table;
  u32_be unknown_116;
  uint8_t unknown_120[8];
  ParticleSlot slots[15];
  i32_be head;  // The oldest slot's index.
  i32_be tail;  // Where the next one goes.
  i32_be count;
  uint8_t unknown_2780[4];
  Vector position;  // Set by ParticlesB::SetPosition.
  Vector direction;  // Emit's: its point less the position, w 1.0.
};
GUEST_OFFSET(ParticlesB, slots, 128);
GUEST_OFFSET(ParticlesB, position, 2784);
GUEST_OFFSET(ParticlesB, head, 2768);
GUEST_OFFSET(ParticlesB, count, 2776);
GUEST_OFFSET(ParticlesB, direction, 2800);
GUEST_SIZE(ParticlesB, 2816);

struct Spark {
  Vector points_0[2];
  Vector velocity;  // Added to the position each tick.
  Vector position;
  Vector tail;  // Where the spark's streak starts.
  u32_be flags[4];  // A color; [3]: the alpha as an integer.
  u32_be active;  // Cleared when its life runs out.
  f32_be size;
  f32_be alpha;
  i32_be life;  // Ticks left.
  Vector trail;  // The position less the tail (x, y and z).
};
GUEST_SIZE(Spark, 128);
GUEST_OFFSET(Spark, velocity, 32);
GUEST_OFFSET(Spark, flags, 80);
GUEST_OFFSET(Spark, life, 108);
GUEST_OFFSET(Spark, trail, 112);

// How a spark moves (SparkSlot::kind).
enum SparkKind : uint32_t {
  kSparkFlying = 0,  // Flies off from its start.
  kSparkStreak = 1,  // Its tail follows the contact point while touching.
  kSparkLoose = 2,   // A streak let go: the tail moves with the velocity.
};

struct SparkSlot {
  Spark spark;
  u32_be kind;  // A SparkKind.
  u32_be unknown_132;  // Emit clears it.
  f32_be streak_length;  // A streak lets go when it grows this long.
  uint8_t unknown_140[4];
};
GUEST_SIZE(SparkSlot, 144);
GUEST_OFFSET(SparkSlot, kind, 128);
GUEST_OFFSET(SparkSlot, streak_length, 136);

// The sparks', ParticlesB's and smoke's table entries.
struct EffectParameters {
  i32_be life;  // Ticks.
  f32_be size;  // Sparks: the largest (the smallest is half of it).
  f32_be alpha;
  u32_be fade_ticks;  // It fades out over its last ones.
};
GUEST_OFFSET(EffectParameters, fade_ticks, 12);

struct Sparks {
  static constexpr uint32_t kVtable = 0x82008724;
  static constexpr int kJitter = 31;

  Overlay overlay;
  i32_be capacity;
  u32_be textures;
  u32_be table;  // An EffectParameters.
  uint8_t unknown_116[12];
  SparkSlot sparks[200];
  i32_be head;  // The oldest spark's index.
  i32_be tail;  // Where the next spark goes.
  i32_be count;
  f32_be spread;  // UpdateStreak's: speed / 600, at most 0.35.
  Vector position;  // Set by Sparks::SetPosition.
  u32_be touching;  // UpdateStreak's: the contact still touches.
  uint8_t unknown_28964[12];
  // [0]: UpdateStreak's contact point; then random offsets within the spread.
  Vector jitter[kJitter];
};
GUEST_OFFSET(Sparks, sparks, 128);
GUEST_OFFSET(Sparks, head, 28928);
GUEST_OFFSET(Sparks, count, 28936);
GUEST_OFFSET(Sparks, spread, 28940);
GUEST_OFFSET(Sparks, position, 28944);
GUEST_OFFSET(Sparks, touching, 28960);
GUEST_OFFSET(Sparks, jitter, 28976);
GUEST_SIZE(Sparks, 29472);

// A skid mark's point: where it is, its two edges and its look.
struct TrailPoint {
  Vector position;
  Vector previous;  // The trail's last position when it was added.
  u32_be flags[4];  // [3]: the alpha as an integer.
  // AddPoint: 1 for a rear wheel's; Update sets it once its life is more
  // than a tick below the table's.
  u32_be aged;
  f32_be width;
  f32_be alpha;
  i32_be life;  // Ticks left.
  Vector step;  // The position less the previous one.
  Vector left;  // The edges: the position less and plus half the width
  Vector right;  // across the step.
  u32_be joint;  // 1 starts a mark (Update sets it on the new oldest point); 2 joins the one before.
  u32_be broken;  // Record sets 1 where the point doesn't follow on from the one before.
  u32_be texture_coord;  // Record's second texture coordinate word for its quads; AddPoint sets 0.
  f32_be max_alpha;
};
GUEST_SIZE(TrailPoint, 128);
GUEST_OFFSET(TrailPoint, step, 64);
GUEST_OFFSET(TrailPoint, joint, 112);
GUEST_OFFSET(TrailPoint, texture_coord, 120);

// Light trail behind a head or tail light.
struct Trail {
  static constexpr uint32_t kVtable = 0x82008658;

  Overlay overlay;
  i32_be capacity;
  u32_be textures;
  u32_be table;
  uint8_t unknown_116[12];
  TrailPoint points[500];
  i32_be head;  // The oldest point's index.
  i32_be tail;  // Where the next point goes.
  i32_be count;
  uint8_t unknown_64140[4];
  Vector last_position;  // Set by Trail::SetLastPosition.
};
GUEST_OFFSET(Trail, table, 112);
GUEST_OFFSET(Trail, points, 128);
GUEST_OFFSET(Trail, head, 64128);
GUEST_OFFSET(Trail, count, 64136);

// A trail's table entry.
struct TrailParameters {
  u32_be life;  // Ticks.
  uint8_t unknown_4[8];
  u32_be fade_ticks;  // The last ticks fade out.
};
GUEST_OFFSET(TrailParameters, fade_ticks, 12);
GUEST_SIZE(Trail, 64160);
GUEST_OFFSET(Trail, last_position, 64144);

// A single sprite (Sprite::Reset, Sprite::ResetStyle2, Sprite::Draw): a
// matrix, then one quad's corners, their colors, texture coordinates and
// texture. The overlays' records build it on their stack.
struct SingleSprite {
  Matrix matrix;
  u32_be hidden;  // Not drawn while set.
  u32_be render_mode;  // The records set 2.
  u32_be style;
  uint8_t unknown_76[4];
  Vector corners[4];
  u32_be colors[4][4];  // Four words a corner.
  f32_be u0, v0, u1, v1;
  u32_be texture;
};
GUEST_OFFSET(SingleSprite, style, 72);
GUEST_OFFSET(SingleSprite, corners, 80);
GUEST_OFFSET(SingleSprite, colors, 144);
GUEST_OFFSET(SingleSprite, u0, 208);
GUEST_OFFSET(SingleSprite, texture, 224);

// A list of up to 500 sprites (SpriteList::Reset, SpriteList::Draw), as
// the trail's record builds two on its stack: a matrix, the sprites' corners
// (4 each), their colors, two texture coordinate words a sprite, the count
// and the texture. Its head is a SingleSprite's.
struct OverlaySpriteList {
  static constexpr uint32_t kSprites = 500;
  static constexpr uint32_t kCorners = 2000;

  Matrix matrix;
  u32_be hidden;
  u32_be render_mode;
  u32_be style;
  uint8_t unknown_76[4];
  Vector corners[kCorners];
  u32_be colors[kCorners][4];  // Four words a corner.
  u32_be texture_coords[2][kSprites];
  u32_be count;
  u32_be texture;
  uint8_t unknown_68088[8];
};
GUEST_OFFSET(OverlaySpriteList, render_mode, 68);
GUEST_OFFSET(OverlaySpriteList, corners, 80);
GUEST_OFFSET(OverlaySpriteList, colors, 32080);
GUEST_OFFSET(OverlaySpriteList, texture_coords, 64080);
GUEST_OFFSET(OverlaySpriteList, count, 68080);
GUEST_SIZE(OverlaySpriteList, 68096);

struct Vehicle;

// What a view is set from: a vehicle, its scene model and a viewport.
struct ViewDesc {
  ptr<Vehicle> vehicle;
  u32_be model;
  u32_be viewport;
};
GUEST_SIZE(ViewDesc, 12);

// What a car's overlays read of it.
struct OverlayView {
  static constexpr uint32_t kVtable = 0x82000A40;

  u32_be vtable;
  ViewDesc desc;
};
GUEST_OFFSET(OverlayView, desc, 4);


// A viewport entry (CarOverlays::ViewportEntry): where a view draws.
struct OverlayViewport {
  u32_be scene;  // Index into the scene table.
  u32_be scene_entry;  // 80-byte entries.
  i32_be camera_pass;
};
GUEST_SIZE(OverlayViewport, 12);
constexpr uint32_t kOverlayViewports = 0x820084E8;
constexpr uint32_t kOverlayViewportWords = 0x82008530;  // Two words an entry.
constexpr uint32_t kOverlayScenes = 0x826B29C8;  // Holds a table of scene addresses.

// An entry of the overlay scenes' table (only the word CarOverlays::Update reads).
struct OverlayScene {
  uint8_t unknown_0[1860];
  u32_be unknown_1860;
};
GUEST_OFFSET(OverlayScene, unknown_1860, 1860);

// What CarOverlays::BindViewport fills.
struct OverlayViewportBinding {
  u32_be scene_entry;
  u32_be camera_pass;
  u32_be words[2];
};
GUEST_SIZE(OverlayViewportBinding, 16);

// What CarOverlays::Init is given.
struct CarOverlaysDesc {
  i32_be viewport;
  i32_be viewport_words;
  u32_be unknown_8;
  i32_be view_slot;
  u32_be unknown_16[3];  // RaceOverlays::Bind: the race data's +4, +28 and +32.
};
GUEST_SIZE(CarOverlaysDesc, 28);

// The car overlays' parameter table (CarOverlays::parameters).
struct CarOverlaysParameters {
  uint8_t unknown_0[4];
  f32_be unknown_4;  // UpdateSmoke's scale while the debug switch is on.
  // A surface that takes marks smokes smoke_base + smoke_slip x the slip.
  f32_be smoke_base;
  f32_be smoke_slip;
  f32_be smoke_slip_size;  // Its puffs' size (at most).
  f32_be smoke_slip_scale;  // WheelSlip's input for the smoke.
  f32_be smoke_surface8;  // Surface 8's smoke a unit of rate.
  f32_be smoke_trailing;  // Smoke a unit of rate while a wheel's smoke ticks last.
  uint8_t unknown_32[12];
  f32_be smoke_size;  // Puff size for surface 8 and the trailing smoke.
  uint8_t unknown_48[20];
  f32_be smoke_surface1;  // Surfaces 1 and 2's smoke a unit of rate.
  uint8_t unknown_72[8];
  f32_be smoke_surface1_size;
  uint8_t unknown_84[68];
  f32_be slip_scale;  // WheelSlip's input for the skid marks.
  u32_be mark_start;  // A wheel leaves marks from this many ticks of slip
  u32_be mark_end;    // to this many.
};
GUEST_OFFSET(CarOverlaysParameters, smoke_slip_scale, 20);
GUEST_OFFSET(CarOverlaysParameters, smoke_size, 44);
GUEST_OFFSET(CarOverlaysParameters, smoke_surface1, 68);
GUEST_OFFSET(CarOverlaysParameters, smoke_surface1_size, 80);
GUEST_OFFSET(CarOverlaysParameters, slip_scale, 152);

// A wheel's counters in CarOverlays.
struct WheelOverlayState {
  u32_be slip_ticks;  // Ticks the wheel has slipped, at most twice mark_end.
  u32_be smoke_ticks;  // Trailing smoke left (at most 25).
  u32_be mark_added;  // The last skid mark point was added.
};
GUEST_SIZE(WheelOverlayState, 12);

// A wheel's smoke accumulator in CarOverlays.
struct WheelSmoke {
  f32_be accumulated;  // Smoke not yet emitted (below 1).
  u32_be unknown_4[11];
};
GUEST_SIZE(WheelSmoke, 48);

// One car's overlays (an entry of the race's overlay list). Slots: 4 Update,
// 5 Record.
struct CarOverlaysSlots {
  static constexpr uint32_t kUpdate = 4;
  static constexpr uint32_t kRecord = 5;
};

struct CarOverlays {
  static constexpr uint32_t kVtable = 0x820084B4;
  static constexpr int kViews = 25;
  static constexpr uint32_t kTextureCount = 41;

  u32_be vtable;
  ptr<OverlayView> views[kViews];
  u32_be textures;  // The texture table (41 entries); the list's first entry shares it.
  u32_be xpr;  // The textures' XPR.
  u32_be textures_loaded;
  i32_be viewport;  // CarOverlaysDesc's first words.
  i32_be viewport_words;
  uint8_t unknown_124[4];
  i32_be view_slot;
  u32_be unknown_132[3];  // [1]: the effects update while 0 or 3.
  u32_be parameters;  // A CarOverlaysParameters.
  ptr<Trail> trails[4];
  ptr<Smoke> smokes[4];
  u32_be unknown_180[5];
  ptr<LightSprite> lights[4];
  u32_be unknown_216[14];
  u32_be unknown_272[14];
  ptr<Sparks> sparks[2];
  ptr<ParticlesB> particles[4];
  ptr<Marker> marker;
  ptr<ModelSprite> model_sprites[9];
  WheelOverlayState wheels[4];
  u32_be unknown_440[12];
  WheelSmoke wheel_smoke[4];
  u32_be gear;  // The vehicle's, as the light sprites last saw it.
  uint8_t unknown_684[4];
  Vector unknown_688;
  Vector unknown_704;
  Vector unknown_720;
  u32_be view_mode;  // The viewport's OverlayScene::unknown_1860; no new marks on the
                     // first two wheels in modes 1 and 2.
  i32_be recorded_view_mode;  // The view mode Record last saw.
  uint8_t unknown_744[4];
  OverlayViewportBinding viewport_binding;
  u32_be sparks_on;  // 1 while UpdateSparks runs (0 after it in view modes 1 and 2).
  u32_be marker_shown;  // Set by UpdateMarker.
  u32_be unknown_772;
  u32_be unknown_776;
  u32_be unknown_780;
  ptr<Vehicle> vehicle;  // The view slot's.
  i32_be racer_id;  // The view slot's, as Update last saw it.
  uint8_t unknown_792[8];
};
GUEST_SIZE(CarOverlays, 800);
GUEST_OFFSET(CarOverlays, views, 4);
GUEST_OFFSET(CarOverlays, textures, 104);
GUEST_OFFSET(CarOverlays, view_slot, 128);
GUEST_OFFSET(CarOverlays, parameters, 144);
GUEST_OFFSET(CarOverlays, wheels, 392);
GUEST_OFFSET(CarOverlays, view_mode, 736);
GUEST_OFFSET(CarOverlays, lights, 200);
GUEST_OFFSET(CarOverlays, sparks, 328);
GUEST_OFFSET(CarOverlays, marker, 352);
GUEST_OFFSET(CarOverlays, model_sprites, 356);
GUEST_OFFSET(CarOverlays, wheel_smoke, 488);
GUEST_OFFSET(CarOverlays, gear, 680);
GUEST_OFFSET(CarOverlays, recorded_view_mode, 740);
GUEST_OFFSET(CarOverlays, viewport_binding, 748);
GUEST_OFFSET(CarOverlays, marker_shown, 768);
GUEST_OFFSET(CarOverlays, vehicle, 784);

// RaceOverlays::Create (sub_8215C158): r3 the race's list of 25.
void RaceOverlaysCreate(guest::Guest& g, ptr<CarOverlays>* list);
// RaceOverlays::Bind (sub_8215C230): r3 the race's list of 25.
void RaceOverlaysBind(guest::Guest& g, ptr<CarOverlays>* list);
// CarOverlays::FindModel (sub_82124F68)
void CarOverlaysFindModel(guest::Guest& g, CarOverlays* overlays);
// Sparks::Emit (sub_8212C760): true when a spark was added.
bool SparksEmit(guest::Guest& g, Sparks* sparks, const Vector* point, double speed,
                const Vector& at);
// ParticlesB::Emit (sub_8212AF10): true when one was added.
bool ParticlesBEmit(guest::Guest& g, ParticlesB* particles, const Vector* point, double strength);
// Smoke::Emit (sub_82129DE0): true when a puff was added.
bool SmokeEmit(guest::Guest& g, Smoke* smoke, double amount, double speed, const SmokePuff* puff,
               uint32_t along_muffler, uint32_t value);
// Trail::AddPoint (sub_82128FF8): true when a point was added.
bool TrailAddPoint(guest::Guest& g, Trail* trail, const Vector* point, double speed, double width,
                   const Vector& up, uint32_t joint, uint32_t rear);
// ModelSprite::Show (sub_82121920): shows the sprite at `position`, facing
// `facing`, as `kind` (1-8). Always true.
bool ModelSpriteShow(guest::Guest& g, ModelSprite* sprite, const Vector* position,
                     const Vector& facing, uint32_t kind, uint32_t position_index,
                     int32_t racer_id, int32_t car_kind);
// RandomRange (sub_8211F2D8): low + (high - low) x rand() / 32767.
float RandomRange(double low, double high);
// rand (sub_82290FA8): 0 to 32767.
int32_t Random();
// Overlay::Overlay (sub_82126068; destructors call it too): the base vtable.
void OverlayConstruct(Overlay* overlay);
// Smoke::~Smoke (sub_8212AD18): returns the smoke.
Smoke* SmokeDestruct(guest::Guest& g, Smoke* smoke);
// RaceOverlays::Destroy (sub_8215C120): r3 the race's list of 25.
void RaceOverlaysDestroy(guest::Guest& g, ptr<CarOverlays>* list);
// Sprite::ResetStyle2 (sub_82123AE0)
void SingleSpriteResetStyle2(SingleSprite* sprite);
struct SceneModel;
// SceneModel::HasPoint (sub_820D9A78)
uint32_t SceneModelHasPoint(const SceneModel* model, int32_t point);
// Sparks::UpdateStreak (sub_8212D4A0)
void SparksUpdateStreak(guest::Guest& g, Sparks* sparks, const Vector* point, uint32_t touching,
                        double speed);
// RaceOverlays::Run (sub_8215BE00) and Record (sub_8215BE80): r3 the race's
// list of 25. Wrapped by subtick.
void RaceOverlaysRun(guest::Guest& g, ptr<CarOverlays>* list);
void RaceOverlaysRecord(guest::Guest& g, ptr<CarOverlays>* list);
// Marker::Record (sub_8212BDA0, vtable slot 7): `pass_index` the camera
// pass. Wrapped by subtick (race_overlay_vectors.cpp).
void MarkerRecord(guest::Guest& g, Marker* marker, uint32_t pass_index);


}  // namespace game
