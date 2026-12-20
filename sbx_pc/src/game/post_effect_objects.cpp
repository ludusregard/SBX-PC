// Native post effect objects: the effects' render
// textures, constructors, destructors and settings, the glare and star
// definitions, and the race's effect table (create, destroy, the per-frame
// flags), the effects' command recording helpers (the states, targets,
// constants, quads and resolves) and each effect's Record.
// src/hooks/post_effects.cpp wraps the glow's and the motion blur's Record
// (--bloom, camera cuts) and calls them here.

#include "base/float_convert.h"
#include "game/post_effect_objects.h"
#include "base/settings.h"
#include "game/command_list.h"
#include "game/c_runtime.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/race_camera.h"
#include "game/render_services.h"
#include "game/scene_target.h"
#include "game/vector_unit.h"
#include "game/video_output.h"
#include "renderer/buffers.h"
#include "renderer/device_resources.h"
#include "renderer/resource_hooks.h"

#include <bit>
#include <cmath>
#include <cstring>


namespace {

using game::Command;
using game::CommandList;
using game::CommandListTake;
using game::CommandListTakeBytes;
using game::CommandListTakeResolve;
using game::SurfaceParameters;
using game::Vector;
using guest::AddressOf;
using guest::Element;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::StackFrame;
using guest::u32_be;

constexpr uint32_t kPostEffectVtable = 0x82008794;  // Base class.
constexpr uint32_t kTextureEffectVtable = 0x8200879C;
constexpr uint32_t kBlurEffectVtable = 0x820087A4;
constexpr uint32_t kColorFilterVtable = 0x820087B4;
constexpr uint32_t kMotionBlurVtable = 0x820087F8;
constexpr uint32_t kGlowVtable = 0x82008800;
constexpr uint32_t kTargetFilterVtable = 0x820087F0;

// The race's post effects (writable): 15 effects, their descriptions
// (36 bytes each), the shared render textures (20 of 36 bytes).
constexpr uint32_t kEffects = 0x826B5A58;
constexpr uint32_t kEffectCount = 15;
constexpr uint32_t kDescriptions = 0x82607408;
constexpr uint32_t kRenderTextures = 0x826B5AA0;
constexpr uint32_t kOwnTexture = 20;  // A render texture index made for its effect alone.
constexpr uint32_t kGlareSurfaceTile = 0x826B5A98;  // EDRAM tile for the effects' surfaces.
constexpr uint32_t kBootTexture = 0x826B5A94;
constexpr uint32_t kBootTextureSource = 0x82607624;
constexpr uint32_t kBootEffect = 14;

// GlareDef::Init's tables (writable): glares (44 bytes) and stars (28).
constexpr uint32_t kGlareTable = 0x826071E0;
constexpr uint32_t kStarTable = 0x82607138;

// Formats the effects' textures and surfaces use.
constexpr uint32_t kColorFormat = 0x1A20015A;
constexpr uint32_t kColorFormat2 = 0x1A220197;
constexpr uint32_t kSurfaceFormat = 0x1A2201BF;
constexpr uint32_t kFloatFormat = 0x2DA2ABA4;
constexpr uint32_t kMotionTextureFormat = 0x2D200199;
constexpr uint32_t kMotionSurfaceFormat = 0x2D20AB8D;
constexpr uint32_t kTargetFormat = 0x18280186;

// A shared render texture: its texture header and physical memory, made
// once and counted.
struct RenderTexture {
  u32_be format;
  u32_be width;
  u32_be height;
  u32_be unknown_12;
  u32_be unknown_16;
  u32_be references;
  u32_be header;  // 52 bytes.
  u32_be memory;
  u32_be index;  // kOwnTexture: freed with its last reference.
};
GUEST_SIZE(RenderTexture, 36);

// An effect's description (the table at 0x82607408), copied into it.
struct PostEffectDesc {
  u32_be type;
  u32_be sort_key;    // The render queue key its chunk is queued with.
  u32_be sort_key_2;  // BlurEffect's first chunk's.
  u32_be width;
  u32_be height;
  u32_be x;  // Where its rectangle starts on the target.
  u32_be y;
  u32_be flags;  // 4: kept between races.
  u32_be camera_pass;  // The camera pass it records after (PostEffects::Record).
};
GUEST_SIZE(PostEffectDesc, 36);
constexpr uint32_t kKeptBetweenRaces = 4;

// A screen vertex the effects draw with: the position, the color, the
// texture coordinates.
struct PostEffectVertex {
  f32_be x, y, z, w;
  f32_be color[4];
  f32_be u, v;
};
GUEST_SIZE(PostEffectVertex, 40);

// Every effect: the description, the frame flags, two sets of vertices (the
// set in use and the vertices added to it), then the class's resources from
// 8064.
struct PostEffect {
  static constexpr uint32_t kSetVertices = 100;

  u32_be vtable;
  PostEffectDesc desc;
  u32_be reset;       // One-shot: no history this frame.
  u32_be no_history;  // Toggled by PostEffects::ToggleNoHistory.
  u32_be updated;     // Set by PostEffects::MarkUpdated.
  u32_be unknown_52;
  PostEffectVertex vertices[2][kSetVertices];
  u32_be vertex_count;  // In the set in use.
  u32_be vertex_set;
  u32_be resources[32];
};
GUEST_OFFSET(PostEffect, reset, 40);
GUEST_OFFSET(PostEffect, vertices, 56);
GUEST_OFFSET(PostEffect, vertex_count, 8056);
GUEST_OFFSET(PostEffect, resources, 8064);

// The effects' virtual slots.
struct PostEffectSlots {
  static constexpr uint32_t kRecord = 0;
  static constexpr uint32_t kDeletingDestructor = 1;
};

// Type 1: five textures (full size, then halves), three surfaces and four
// settings.
struct BlurEffect {
  u32_be vtable;
  uint8_t unknown_4[8060];
  u32_be textures[5];
  u32_be surfaces[3];
  f32_be settings[4];
};
GUEST_OFFSET(BlurEffect, textures, 8064);
GUEST_OFFSET(BlurEffect, surfaces, 8084);
GUEST_OFFSET(BlurEffect, settings, 8096);
GUEST_SIZE(BlurEffect, 8112);

// Type 2: its texture, two words, two colors and three settings (slots 11
// to 13 read them).
struct ColorFilter {
  u32_be vtable;
  uint8_t unknown_4[8060];
  u32_be texture;
  u32_be unknown_8068;
  u32_be unknown_8072;
  uint8_t unknown_8076[4];
  f32_be color[4];
  f32_be color2[4];
  f32_be settings[3];
  uint8_t unknown_8124[4];
};
GUEST_OFFSET(ColorFilter, color, 8080);
GUEST_OFFSET(ColorFilter, settings, 8112);
GUEST_SIZE(ColorFilter, 8128);

// Type 3: two textures, two surfaces (the blur's target and its depth), the
// camera pass's view-projection as last taken and the one before it, and its
// settings.
struct MotionBlur {
  u32_be vtable;
  PostEffectDesc desc;
  uint8_t unknown_40[8024];
  u32_be textures[2];
  u32_be surfaces[2];
  game::Matrix view_projection;
  game::Matrix previous_view_projection;
  f32_be settings[4];
};
GUEST_OFFSET(MotionBlur, view_projection, 8080);
GUEST_OFFSET(MotionBlur, previous_view_projection, 8144);
GUEST_OFFSET(MotionBlur, settings, 8208);
GUEST_SIZE(MotionBlur, 8224);

// The star half of a glare definition: its lines, then colors.
struct StarDef {
  struct Line {
    u32_be unknown_0;
    f32_be unknown_4;
    f32_be unknown_8;
    f32_be angle;  // Radians: an equal share of the turn each.
  };
  u32_be count;
  Line lines[6];
  f32_be unknown_100;
  u32_be unknown_104;
  uint8_t unknown_108[4];
  Vector colors[8];
};
GUEST_OFFSET(StarDef, unknown_100, 100);
GUEST_OFFSET(StarDef, colors, 112);
GUEST_SIZE(StarDef, 240);

struct GlareDef {
  f32_be settings[10];
  uint8_t unknown_40[8];
  StarDef star;
};
GUEST_OFFSET(GlareDef, star, 48);
GUEST_SIZE(GlareDef, 288);

// Type 0: the glare, 15 textures, 6 surfaces and 11 settings.
// Textures: 0 full size, 1 an eighth, 2 to 7 the star lines' (a quarter),
// 8 a quarter, 9 to 13 the float chain (64 to 1 texels), 14 a quarter of its
// own (the last frame's bloom, the cross-fade's history).
struct Glow {
  static constexpr int kSettings = 11;
  static constexpr int kStrength = 4;       // c33's y.
  static constexpr int kHistoryWeight = 6;  // The cross-fade's vertex alpha.
  static constexpr int kStarLength = 8;     // Scales the star taps' offsets.
  static constexpr int kStarFalloff = 9;    // The star taps' falloff base.
  static constexpr int kFirstLineTexture = 2;
  static constexpr int kHistoryTexture = 14;

  u32_be vtable;
  uint8_t unknown_4[8060];
  GlareDef glare;
  u32_be textures[15];
  u32_be targets[6];
  f32_be settings[kSettings];  // Slots 2 to 12 set them, 13 to 23 read them.
};
GUEST_OFFSET(Glow, glare, 8064);
GUEST_OFFSET(Glow, textures, 8352);
GUEST_OFFSET(Glow, targets, 8412);
GUEST_OFFSET(Glow, settings, 8436);
GUEST_SIZE(Glow, 8480);

// GlareDef::Init's tables.
struct GlareEntry {
  f32_be settings[5];
  u32_be star;  // The star entry.
  f32_be settings2[5];
};
GUEST_SIZE(GlareEntry, 44);
struct StarEntry {
  u32_be count;
  u32_be unknown_4;
  f32_be unknown_8;
  f32_be unknown_12;
  f32_be unknown_16;
  f32_be unknown_20;
  u32_be unknown_24;
};
GUEST_SIZE(StarEntry, 28);


u32_be& Word(uint32_t address) { return *At<u32_be>(address); }
u32_be* Effects() { return At<u32_be>(kEffects); }

using base::QuietNaN;

// --- Render textures ---

// RenderTexture::Release (sub_82131C30): one reference less; the last frees
// the memory (XPhysicalFree) and the header.
void ReleaseRenderTexture(Guest& g, RenderTexture* texture) {
  if (texture->references == 0) {
    return;
  }
  texture->references -= 1;
  if (texture->references != 0) {
    return;
  }
  game::memory::FreePhysical(uint32_t(texture->memory));  // XPhysicalFree
  game::memory::OperatorDelete(g, uint32_t(texture->header));  // operator delete
  texture->memory = 0;
  texture->header = 0;
}

// RenderTexture::Create (sub_82131C90): the header set up
// (XGSetTextureHeader) and
// physical memory for it; whether it got the memory.
bool CreateRenderTexture(Guest& g, RenderTexture* texture, uint32_t format, uint32_t width,
                         uint32_t height, uint32_t index, uint32_t unknown_12, uint32_t unknown_16) {
  StackFrame frame(g.ctx, 144);
  texture->index = index;
  texture->format = format;
  texture->unknown_12 = unknown_12;
  texture->unknown_16 = unknown_16;
  texture->width = width;
  texture->height = height;
  const uint32_t header = game::memory::OperatorNew(g, 52u);  // operator new
  texture->header = header;
  const uint32_t size = renderer::device::SetTextureHeader(
      g, uint32_t(texture->width), uint32_t(texture->height), 1u, 0u, uint32_t(texture->format), 0u,
      0u, 0u, 0u, header, 0u, 0u);
  const uint32_t memory = game::memory::AllocatePhysical(g, size, -1, 0u, 1028u);  // XPhysicalAlloc (any address)
  texture->memory = memory;
  if (memory == 0) {
    return false;
  }
  game::RelocateResource(g, At<game::GpuResource>(uint32_t(texture->header)), memory);  // Resource::Relocate
  return true;
}

// RenderTextures::Acquire (sub_82131D50): the shared texture at `index`
// (made if unused), or a new one of its own for index 20 or when the index
// is used with other parameters; one reference more.
RenderTexture* AcquireRenderTexture(Guest& g, uint32_t index, uint32_t format, uint32_t width,
                                    uint32_t height, uint32_t unknown_12, uint32_t unknown_16) {
  StackFrame frame(g.ctx, 160);
  RenderTexture* texture = nullptr;
  bool own = index == kOwnTexture;
  if (!own) {
    RenderTexture* shared = Element<RenderTexture>(kRenderTextures, index);
    if (shared->references == 0) {
      CreateRenderTexture(g, shared, format, width, height, index, unknown_12, unknown_16);
      texture = shared;
    } else if (int32_t(uint32_t(shared->format)) == int32_t(format) && shared->width == width &&
               shared->height == height && shared->unknown_12 == unknown_12 &&
               shared->unknown_16 == unknown_16) {
      texture = shared;
    } else {
      own = true;  // Used with other parameters: one of its own.
    }
  }
  if (own) {
    texture = At<RenderTexture>(
        game::memory::OperatorNew(g, uint32_t(sizeof(RenderTexture))));  // operator new
    if (texture != nullptr) {
      texture->references = 0;
      texture->header = 0;
      texture->memory = 0;
    }
    CreateRenderTexture(g, texture, format, width, height, kOwnTexture, unknown_12, unknown_16);
  }
  texture->references += 1;
  return texture;
}

// RenderTextures::Release (sub_82131EB0): a reference released; a texture of
// its own (index 20) freed with it.
void ReleaseTexture(Guest& g, u32_be* slot) {
  RenderTexture* texture = At<RenderTexture>(*slot);
  ReleaseRenderTexture(g, texture);
  texture = At<RenderTexture>(*slot);
  if (texture->index == kOwnTexture) {
    game::memory::OperatorDelete(g, texture);  // operator delete
    *slot = 0;
  }
}

// The device is held while surfaces are released (VideoOutput::LockDevice,
// sub_82573468, and UnlockDevice, sub_825734A8, which takes a word).
uint32_t DeviceOutput(Guest& g) {
  const uint32_t display = Word(game::kDisplay);
  const uint32_t output = g.CallVirtual(At<uint8_t>(display), game::DisplaySlots::kVideoOutput);
  return g.CallVirtual(At<uint8_t>(output), game::VideoOutputSlots::kSettings);
}

// PostEffect::ReleaseSurface (sub_82132738): Resource::Release (sub_822A3DB8)
// with the device held; the slot cleared.
void ReleaseTarget(Guest& g, u32_be* slot) {
  StackFrame frame(g.ctx, 112);
  u32_be* device = At<u32_be>(frame.Local(80));
  *device = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)));
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(uint32_t(*slot)));
  *slot = 0;
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)), device);
}

// Device::CreateSurface (sub_822A3410) with parameters on the frame at
// `parameters`: zero, the tile from 0x826B5A98 where `tiled`.
uint32_t CreateSurface(Guest& g, StackFrame& frame, uint32_t parameters, uint32_t width,
                       uint32_t height, uint32_t format, bool tiled) {
  SurfaceParameters* at = At<SurfaceParameters>(frame.Local(parameters));
  at->edram_tile = 0;
  at->unknown_4 = 0;
  at->unknown_8 = 0;
  if (tiled) {
    at->edram_tile = Word(kGlareSurfaceTile);
  }
  return renderer::device::CreateSurface(g, width, height, format, 0u, AddressOf(at));
}

// --- Construction ---

// The base constructor's part every effect shares: the description copied
// (memcpy), the flags set.
void ConstructBase(Guest& g, PostEffect* effect, const PostEffectDesc* desc, uint32_t vtable) {
  effect->vtable = kPostEffectVtable;
  renderer::Memcpy(g, AddressOf(&effect->desc), AddressOf(desc), uint32_t(sizeof(PostEffectDesc)));  // memcpy
  effect->reset = 1;
  effect->no_history = 0;
  effect->updated = 0;
  effect->unknown_52 = 0;
  effect->vertex_count = 0;
  effect->vertex_set = 0;
  effect->vtable = vtable;
}

uint32_t Acquire(Guest& g, uint32_t index, uint32_t format, uint32_t width, uint32_t height,
                 uint32_t unknown_12 = 0, uint32_t unknown_16 = 0) {
  return AddressOf(AcquireRenderTexture(g, index, format, width, height, unknown_12, unknown_16));
}

// TextureEffect::TextureEffect (sub_821325E8): one full-size texture.
void ConstructTextureEffect(Guest& g, PostEffect* effect, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  ConstructBase(g, effect, desc, kTextureEffectVtable);
  effect->resources[0] = 0;
  effect->resources[0] = Acquire(g, 1, kColorFormat, effect->desc.width, effect->desc.height,
                                 effect->desc.x, effect->desc.y);
}

// BlurEffect::BlurEffect (sub_82132EE8)
void ConstructBlurEffect(Guest& g, BlurEffect* effect, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 128);
  PostEffect* base = reinterpret_cast<PostEffect*>(effect);
  ConstructBase(g, base, desc, kBlurEffectVtable);
  for (u32_be& texture : effect->textures) {
    texture = 0;
  }
  for (u32_be& surface : effect->surfaces) {
    surface = 0;
  }
  effect->settings[0] = 40.0f;
  effect->settings[1] = 25.0f;
  effect->settings[2] = 300.0f;
  effect->settings[3] = 0.0f;
  const uint32_t width = base->desc.width;
  const uint32_t height = base->desc.height;
  effect->textures[0] = Acquire(g, 1, kColorFormat, width, height);
  effect->textures[1] = Acquire(g, 2, kColorFormat2, base->desc.width, base->desc.height);
  effect->textures[2] = Acquire(g, 4, kColorFormat, base->desc.width / 2, base->desc.height / 2);
  effect->textures[3] = Acquire(g, 5, kColorFormat, base->desc.width / 4, base->desc.height / 4);
  effect->textures[4] = Acquire(g, 6, kColorFormat, base->desc.width / 8, base->desc.height / 8);
  // One parameters record for the three.
  effect->surfaces[0] =
      CreateSurface(g, frame, 80, base->desc.width / 2, base->desc.height / 2, kSurfaceFormat, true);
  effect->surfaces[1] = renderer::device::CreateSurface(
      g, base->desc.width / 4, base->desc.height / 4, kSurfaceFormat, 0u, frame.Local(80));
  effect->surfaces[2] = renderer::device::CreateSurface(
      g, base->desc.width / 8, base->desc.height / 8, kSurfaceFormat, 0u, frame.Local(80));
}

// ColorFilter::ColorFilter (sub_82133B20)
void ConstructColorFilter(Guest& g, ColorFilter* filter, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  PostEffect* base = reinterpret_cast<PostEffect*>(filter);
  ConstructBase(g, base, desc, kColorFilterVtable);
  filter->texture = 0;
  filter->unknown_8068 = 0;
  filter->unknown_8072 = 0;
  filter->color[0] = 1.0f;
  filter->color[1] = 1.0f;
  filter->color[2] = 1.0f;
  filter->color[3] = 0.0f;
  filter->color2[0] = 0.0f;
  filter->color2[1] = 1.0f;
  filter->color2[2] = 1.0f;
  filter->color2[3] = 1.0f;
  for (f32_be& setting : filter->settings) {
    setting = 0.0f;
  }
  filter->texture = Acquire(g, 1, kColorFormat, base->desc.width, base->desc.height,
                            base->desc.x, base->desc.y);
}

// TargetFilter::TargetFilter (sub_82134580): one full-size surface.
void ConstructTargetFilter(Guest& g, PostEffect* filter, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 112);
  ConstructBase(g, filter, desc, kTargetFilterVtable);
  filter->resources[0] = 0;
  filter->resources[0] =
      CreateSurface(g, frame, 80, filter->desc.width, filter->desc.height, kTargetFormat, false);
}

// MotionBlur::MotionBlur (sub_82134C08): identity matrices (copied from the
// frame), its settings (finer when the description's last word is set), two
// textures and two half-size surfaces.
void ConstructMotionBlur(Guest& g, MotionBlur* blur, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 224);
  PostEffect* base = reinterpret_cast<PostEffect*>(blur);
  ConstructBase(g, base, desc, kMotionBlurVtable);
  for (u32_be& texture : blur->textures) {
    texture = 0;
  }
  for (u32_be& surface : blur->surfaces) {
    surface = 0;
  }
  blur->settings[0] = 0.4f;
  blur->settings[1] = 0.035f;
  blur->settings[2] = 0.5f;
  blur->settings[3] = 8.0f;
  if (blur->desc.camera_pass != 0) {
    blur->settings[0] = 0.5f;
    blur->settings[1] = 0.07f;
    blur->settings[3] = 4.0f;
  }
  Vector* identity = At<Vector>(frame.Local(112));
  for (uint32_t row = 0; row < 4; row++) {
    for (uint32_t column = 0; column < 4; column++) {
      (&identity[row].x)[column] = row == column ? 1.0f : 0.0f;
    }
  }
  renderer::Memcpy(g, AddressOf(&blur->view_projection), AddressOf(identity), 64u);  // memcpy
  renderer::Memcpy(g, AddressOf(&blur->previous_view_projection), AddressOf(identity), 64u);  // memcpy
  blur->textures[0] = Acquire(g, kOwnTexture, kMotionTextureFormat, base->desc.width / 2,
                              base->desc.height / 2);
  blur->textures[1] = Acquire(g, 1, kColorFormat, base->desc.width, base->desc.height,
                              base->desc.x, base->desc.y);
  blur->surfaces[0] = CreateSurface(g, frame, 96, base->desc.width / 2, base->desc.height / 2,
                                    kMotionSurfaceFormat, false);
  blur->surfaces[1] = CreateSurface(g, frame, 80, base->desc.width / 2, base->desc.height / 2,
                                    kColorFormat2, true);
}

// GlareDef::GlareDef (sub_8212DAC8)
void ConstructGlareDef(GlareDef* glare) {
  for (Vector& color : glare->star.colors) {
    color.w = 1.0f;
  }
  glare->star.unknown_100 = 0.0f;
  glare->star.count = 0;
  glare->star.unknown_104 = 0;
  for (uint32_t i = 0; i < 3; i++) {
    glare->settings[i] = 0.0f;
  }
  for (uint32_t i = 4; i < 10; i++) {
    glare->settings[i] = 0.0f;
  }
}

// StarDef::Init (sub_8212D7E8): `count` lines at equal angles, then the
// star's colors. (The game builds the colors in the stack's red zone first.)
void InitStar(StarDef* star, uint32_t count, uint32_t line_word, double a, double b,
              double setting, uint32_t word) {
  star->unknown_104 = word;
  star->unknown_100 = float(setting);
  star->count = count;
  const float step = float(360.0f / float(count)) * 0.0174532924f;
  for (uint32_t i = 0; i < star->count; i++) {
    StarDef::Line* line = Element<StarDef::Line>(AddressOf(star->lines), i);
    line->unknown_4 = float(a);
    line->unknown_8 = float(b);
    line->unknown_0 = line_word;
    line->angle = float(i) * step;
  }
  static constexpr float kColors[8][4] = {
      {0.5f, 0.5f, 0.5f, 0.0f}, {0.8f, 0.3f, 0.3f, 0.0f}, {1.0f, 0.2f, 0.2f, 0.0f},
      {0.5f, 0.2f, 0.6f, 0.0f}, {0.2f, 0.2f, 1.0f, 0.0f}, {0.2f, 0.3f, 0.7f, 0.0f},
      {0.2f, 0.6f, 0.2f, 0.0f}, {0.3f, 0.5f, 0.3f, 0.0f},
  };
  for (uint32_t i = 0; i < 8; i++) {
    star->colors[i] = Vector{kColors[i][0], kColors[i][1], kColors[i][2], kColors[i][3]};
  }
}

// GlareDef::Init (sub_8212D9E0): glare `index`'s settings from its table and
// its star's.
void InitGlare(GlareDef* glare, uint32_t index) {
  const GlareEntry* entry = Element<GlareEntry>(kGlareTable, index);
  for (uint32_t i = 0; i < 5; i++) {
    glare->settings[i] = QuietNaN(entry->settings[i]);
  }
  for (uint32_t i = 0; i < 5; i++) {
    glare->settings[5 + i] = QuietNaN(entry->settings2[i]);
  }
  const StarEntry* star = Element<StarEntry>(kStarTable, entry->star);
  InitStar(&glare->star, star->count, star->unknown_4, star->unknown_8, star->unknown_12,
           star->unknown_20, star->unknown_24);
}

// Glow::Glow (sub_821370E8): the glare (definition 4), its 15 textures and 6
// surfaces, its settings.
void ConstructGlow(Guest& g, Glow* glow, const PostEffectDesc* desc) {
  StackFrame frame(g.ctx, 144);
  PostEffect* base = reinterpret_cast<PostEffect*>(glow);
  ConstructBase(g, base, desc, kGlowVtable);
  ConstructGlareDef(&glow->glare);
  for (u32_be& texture : glow->textures) {
    texture = 0;
  }
  for (u32_be& target : glow->targets) {
    target = 0;
  }
  static constexpr float kSettings[Glow::kSettings] = {1.0f, 0.5f, 0.45f, 0.27f, 1.5f, 1.6f,
                                                         0.5f, 0.7f, 1.0f,  0.2f,  0.0f};
  for (int i = 0; i < Glow::kSettings; i++) {
    glow->settings[i] = kSettings[i];
  }
  InitGlare(&glow->glare, 4);
  const uint32_t width = base->desc.width;
  const uint32_t height = base->desc.height;
  glow->textures[0] = Acquire(g, 1, kColorFormat, width, height);
  glow->textures[1] = Acquire(g, 6, kColorFormat, base->desc.width / 8, base->desc.height / 8);
  for (uint32_t i = 0; i < 6; i++) {
    glow->textures[2 + i] = Acquire(g, 7 + i, kColorFormat, base->desc.width / 4, base->desc.height / 4);
  }
  glow->textures[8] = Acquire(g, 13, kColorFormat, base->desc.width / 4, base->desc.height / 4);
  glow->textures[9] = Acquire(g, 14, kFloatFormat, 64, 64);
  glow->textures[10] = Acquire(g, 15, kFloatFormat, 16, 16);
  glow->textures[11] = Acquire(g, 16, kFloatFormat, 4, 4);
  glow->textures[12] = Acquire(g, 17, kFloatFormat, 1, 1);
  glow->textures[13] = Acquire(g, 18, kFloatFormat, 1, 1);
  glow->textures[14] = Acquire(g, 20, kColorFormat, base->desc.width / 4, base->desc.height / 4);
  glow->targets[0] =
      CreateSurface(g, frame, 80, base->desc.width / 4, base->desc.height / 4, kSurfaceFormat, true);
  glow->targets[1] = renderer::device::CreateSurface(g, base->desc.width / 8, base->desc.height / 8,
                                                     kSurfaceFormat, 0u, frame.Local(80));
  glow->targets[2] =
      renderer::device::CreateSurface(g, 64u, 64u, kFloatFormat, 0u, frame.Local(80));
  glow->targets[3] =
      renderer::device::CreateSurface(g, 16u, 16u, kFloatFormat, 0u, frame.Local(80));
  glow->targets[4] = renderer::device::CreateSurface(g, 4u, 4u, kFloatFormat, 0u, frame.Local(80));
  glow->targets[5] = renderer::device::CreateSurface(g, 1u, 1u, kFloatFormat, 0u, frame.Local(80));
}

// --- Destruction ---

// TextureEffect's deleting destructor (sub_82132688)
void DestroyTextureEffect(Guest& g, PostEffect* effect) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  effect->vtable = kTextureEffectVtable;
  ReleaseTexture(g, &effect->resources[0]);
  effect->vtable = kPostEffectVtable;
}

// BlurEffect::~BlurEffect (sub_82133130)
void DestroyBlurEffect(Guest& g, BlurEffect* effect) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  effect->vtable = kBlurEffectVtable;
  for (int i = 2; i >= 0; i--) {
    ReleaseTarget(g, &effect->surfaces[i]);
  }
  for (int i = 4; i >= 0; i--) {
    ReleaseTexture(g, &effect->textures[i]);
  }
  effect->vtable = kPostEffectVtable;
}

// ColorFilter::~ColorFilter (sub_82133C80)
void DestroyColorFilter(Guest& g, ColorFilter* filter) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  filter->vtable = kColorFilterVtable;
  ReleaseTexture(g, &filter->texture);
  filter->vtable = kPostEffectVtable;
}

// MotionBlur::~MotionBlur (sub_82134E68)
void DestroyMotionBlur(Guest& g, MotionBlur* blur) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  blur->vtable = kMotionBlurVtable;
  ReleaseTarget(g, &blur->surfaces[1]);
  ReleaseTarget(g, &blur->surfaces[0]);
  ReleaseTexture(g, &blur->textures[1]);
  ReleaseTexture(g, &blur->textures[0]);
  blur->vtable = kPostEffectVtable;
}

// Glow::~Glow (sub_82135908)
void DestroyGlow(Guest& g, Glow* glow) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  glow->vtable = kGlowVtable;
  for (int i = 5; i >= 0; i--) {
    ReleaseTarget(g, &glow->targets[i]);
  }
  for (int i = 14; i >= 0; i--) {
    ReleaseTexture(g, &glow->textures[i]);
  }
  glow->vtable = kPostEffectVtable;
}

void DeleteIfFlagged(Guest& g, void* object, uint32_t flags) {
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
}

// --- The race's effects ---

// PostEffects::Create (sub_821374F0): effect `index` made from its
// description, unless there; the device held while it's made (when the
// caller hasn't, `device` 0). The device word is the parameter's home.
void CreateEffect(Guest& g, uint32_t device, uint32_t index) {
  StackFrame frame(g.ctx, 128);
  u32_be* held = At<u32_be>(frame.Local(148));
  *held = device;
  const bool lock = device == 0;
  if (lock) {
    *held = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)));
  }
  const PostEffectDesc* desc = Element<PostEffectDesc>(kDescriptions, index);
  static constexpr uint32_t kSizes[6] = {8480, 8112, 8128, 8224, 8068, 8068};
  const uint32_t type = desc->type;
  if (type <= 5 && *Element<u32_be>(kEffects, index) == 0) {
    const uint32_t object = game::memory::OperatorNew(g, kSizes[type]);  // operator new
    if (object != 0) {
      switch (type) {
        case 0:
          ConstructGlow(g, At<Glow>(object), desc);
          break;
        case 1:
          ConstructBlurEffect(g, At<BlurEffect>(object), desc);
          break;
        case 2:
          ConstructColorFilter(g, At<ColorFilter>(object), desc);
          break;
        case 3:
          ConstructMotionBlur(g, At<MotionBlur>(object), desc);
          break;
        case 4:
          ConstructTextureEffect(g, At<PostEffect>(object), desc);
          break;
        default:
          ConstructTargetFilter(g, At<PostEffect>(object), desc);
          break;
      }
    }
    *Element<u32_be>(kEffects, index) = object;
  }
  if (lock) {
    game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)), held);
  }
}

// PostEffects::InitBoot (sub_82137710): the boot texture
// (sub_822A5F28 from 0x82607624) and effect 14.
void InitBoot(Guest& g, uint32_t device) {
  StackFrame frame(g.ctx, 112);
  u32_be* held = At<u32_be>(frame.Local(132));
  *held = device;
  const bool lock = device == 0;
  if (lock) {
    *held = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)));
  }
  Word(kBootTexture) = renderer::device::CreateVertexDeclaration(g, kBootTextureSource);
  CreateEffect(g, *held, kBootEffect);
  if (lock) {
    game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(DeviceOutput(g)), held);
  }
}

// PostEffects::MarkUpdated (sub_821324E0)
void MarkUpdated() {
  for (uint32_t i = 0; i < kEffectCount; i++) {
    if (PostEffect* effect = At<PostEffect>(Effects()[i])) {
      effect->updated = 1;
    }
  }
}

// PostEffects::Record (sub_82132438, a part of the draw step): each effect
// whose camera pass (its description's +32) was recorded this frame records
// its commands, unless its +52 is set; then its vertices start over in the
// other set.
void RecordEffects(Guest& g) {
  for (uint32_t i = 0; i < kEffectCount; i++) {
    PostEffect* effect = At<PostEffect>(Effects()[i]);
    if (effect == nullptr) {
      continue;
    }
    const uint32_t pass_index = Element<PostEffectDesc>(kDescriptions, i)->camera_pass;
    const uint32_t pass = game::kCameraPasses + pass_index * uint32_t(sizeof(game::CameraPass));
    if (pass == 0 || At<game::CameraPass>(pass)->enabled == 0 || effect->unknown_52 != 0) {
      continue;
    }
    g.CallVirtual(effect, PostEffectSlots::kRecord);
    effect = At<PostEffect>(Effects()[i]);
    effect->vertex_count = 0;
    effect->updated = 0;
    effect->vertex_set = effect->vertex_set ^ 1;
  }
}

// PostEffects::Get (sub_821325C0): effect `index`, 0 for none.
uint32_t GetEffect(uint32_t index) { return Effects()[index]; }

// PostEffects::ToggleNoHistory (sub_82132510)
void ToggleNoHistory() {
  for (uint32_t i = 0; i < kEffectCount; i++) {
    if (PostEffect* effect = At<PostEffect>(Effects()[i])) {
      effect->no_history = effect->no_history == 0 ? 1 : 0;
    }
  }
}

// PostEffects::DestroyRace (sub_82132548): the effects not kept between
// races deleted.
void DestroyRace(Guest& g) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  for (uint32_t i = 0; i < kEffectCount; i++) {
    PostEffect* effect = At<PostEffect>(Effects()[i]);
    if (effect == nullptr || (effect->desc.flags & kKeptBetweenRaces) != 0) {
      continue;
    }
    g.CallVirtual(effect, PostEffectSlots::kDeletingDestructor, 1u);
    Effects()[i] = 0;
  }
}


// --- Recording: the effects' command list helpers ---

Command* NextCommand(Guest& g, CommandList* list) { return At<Command>(CommandListTake(g, list, 1)); }

// A command's first slot: the command, its payload's slot count, the argument.
void PutCommand(Guest& g, CommandList* list, uint32_t command, uint32_t count, uint32_t argument) {
  Command* slot = NextCommand(g, list);
  slot->command = command;
  slot->count = count;
  slot->argument = argument;
}

// A render state payload: the state and its value.
void PutState(Guest& g, CommandList* list, uint32_t state, uint32_t value) {
  Command* slot = NextCommand(g, list);
  slot->command = state;
  slot->count = value;
}

// A sampler state payload: the sampler, the state, the value.
void PutSamplerState(Guest& g, CommandList* list, uint32_t sampler, uint32_t state, uint32_t value) {
  PutCommand(g, list, sampler, state, value);
}

// The render states the effects draw with and the ones put back after
// (each list's state, then its value).
constexpr uint32_t kBeginStates[8][2] = {{96, 0},  {40, 0},  {308, 0}, {328, 1},
                                         {312, 0}, {316, 0}, {320, 0}, {324, 0}};
constexpr uint32_t kEndStates[8][2] = {{60, 0},  {40, 1},  {308, 1}, {328, 0},
                                       {312, 1}, {316, 1}, {320, 1}, {324, 1}};
constexpr uint32_t kDefaultViewport = 0x00010001;

// The commands' close: command 3 with the viewport word.
Command* PutViewportClose(Guest& g, CommandList* list) {
  PutCommand(g, list, 3, 1, 0);
  Command* slot = NextCommand(g, list);
  slot->command = 0;
  slot->count = kDefaultViewport;
  return slot;
}

// PostEffect::RecordBeginStates (sub_82131F00): command 34 (its payload slot
// left as it is), samplers 0-4 clamped (states 0 and 4 to 2), the effects'
// render states, then the close. Returns the last slot.
Command* RecordBeginStates(Guest& g, CommandList* list) {
  PutCommand(g, list, 34, 1, 0);
  CommandListTake(g, list, 1);
  PutCommand(g, list, 2, 10, 0);
  for (uint32_t sampler = 0; sampler < 5; sampler++) {
    PutSamplerState(g, list, sampler, 0, 2);
    PutSamplerState(g, list, sampler, 4, 2);
  }
  PutCommand(g, list, 1, 8, 0);
  for (const auto& state : kBeginStates) {
    PutState(g, list, state[0], state[1]);
  }
  return PutViewportClose(g, list);
}

// PostEffect::RecordEndStates (sub_821321C8): command 35 (its payload slot
// left as it is), the render states put back, then the close. Returns the
// last slot.
Command* RecordEndStates(Guest& g, CommandList* list) {
  PutCommand(g, list, 35, 1, 0);
  CommandListTake(g, list, 1);
  PutCommand(g, list, 1, 8, 0);
  for (const auto& state : kEndStates) {
    PutState(g, list, state[0], state[1]);
  }
  return PutViewportClose(g, list);
}

// PostEffect::RecordTargets (sub_82132350): `surface` on render targets 0-3
// (command 23), then `depth` as the depth surface (command 24). Returns the
// last slot.
Command* RecordTargets(Guest& g, CommandList* list, uint32_t surface, uint32_t depth) {
  PutCommand(g, list, 23, 4, 0);
  for (uint32_t target = 0; target < 4; target++) {
    PutState(g, list, target, surface);
  }
  PutCommand(g, list, 24, 1, 0);
  Command* slot = NextCommand(g, list);
  slot->command = depth;
  return slot;
}

// PostEffect::RecordPixelConstants (sub_821327D8): the 16 bytes at `values`
// into pixel constant `first` (command 7; `count` in the header, one slot).
// Returns that slot.
Command* RecordPixelConstants(Guest& g, CommandList* list, const void* values, uint32_t first,
                          uint32_t count) {
  PutCommand(g, list, 7, count, (first << 8) | 0x01010000u | count);
  Command* slot = NextCommand(g, list);
  std::memcpy(slot, values, 16);
  return slot;
}

// PostEffect::RecordPixelBool (sub_82132848): `value` into pixel boolean
// constant `index`. Returns the value's slot.
uint32_t RecordPixelBool(Guest& g, CommandList* list, uint32_t value, uint32_t index) {
  PutCommand(g, list, 7, 1, (index << 8) | 0x01020001u);
  const uint32_t slot = CommandListTakeBytes(g, list, 4, false);
  *At<u32_be>(slot) = value;
  return slot;
}

// PostEffect::RecordTexelSize (sub_821328B0): 1 / width and 1 / height into
// pixel constant c32 (z and w 0). Returns the constants' slot.
Command* RecordTexelSize(Guest& g, CommandList* list, double width, double height) {
  g.ctx.fpscr.disableFlushMode();
  const f32_be size[4] = {float(1.0 / width), float(1.0 / height), 0.0f, 0.0f};
  return RecordPixelConstants(g, list, size, 32, 1);
}

// PostEffect::AddQuad (sub_82132908): a triangle with its corners at the
// rectangle's top left, top right and bottom left (from the effect's origin
// when `at_origin`, else from 0), every color channel `shade`, alpha 1,
// added to the vertex set in use. Returns its first vertex.
PostEffectVertex* AddQuad(Guest& g, PostEffect* effect, uint32_t width, uint32_t height,
                          bool at_origin, double shade) {
  g.ctx.fpscr.disableFlushMode();
  const uint32_t count = effect->vertex_count;
  const uint32_t index = effect->vertex_set * PostEffect::kSetVertices + count;
  PostEffectVertex* corner =
      At<PostEffectVertex>(AddressOf(&effect->vertices[0][0]) + index * sizeof(PostEffectVertex));
  effect->vertex_count = count + 3;
  const uint32_t x0 = at_origin ? uint32_t(effect->desc.x) : 0;
  const uint32_t y0 = at_origin ? uint32_t(effect->desc.y) : 0;
  const float x = float(x0);
  const float y = float(y0);
  const float right = float(width) + x;
  const float bottom = float(height) + y;
  const float c = float(shade);
  const float corners[3][4] = {{x, y, 0.0f, 0.0f}, {right, y, 1.0f, 0.0f}, {x, bottom, 0.0f, 1.0f}};
  for (const auto& at : corners) {
    corner->x = at[0];
    corner->y = at[1];
    corner->z = 1.0f;
    corner->w = 1.0f;
    corner->color[0] = c;
    corner->color[1] = c;
    corner->color[2] = c;
    corner->color[3] = 1.0f;
    corner->u = at[2];
    corner->v = at[3];
    corner++;
  }
  return corner - 3;
}

constexpr uint32_t kResolveColorFormat = 0x18280186;
constexpr uint32_t kResolveTextureFormat = 0x1A220197;

// PostEffect::RecordResolve (sub_82132A30): a resolve (command 25) of the
// target into `texture`; `target_index` (when not 0) goes into the flags'
// top bits; `rectangle`: only the effect's rectangle. Returns the record.
game::ResolveItem* RecordResolve(Guest& g, const PostEffect* effect, CommandList* list, uint32_t texture,
                   uint32_t flags, uint32_t target_index, bool rectangle) {
  PutCommand(g, list, 25, 1, 0);
  game::ResolveItem* record = At<game::ResolveItem>(CommandListTakeResolve(g, list, false));
  if (target_index != 0) {
    flags |= target_index << 26;
  }
  record->flags = 2;
  if (rectangle) {
    record->flags = 3;
    record->source_rect.left = effect->desc.x;
    record->source_rect.top = effect->desc.y;
    record->source_rect.right = effect->desc.width + effect->desc.x;
    record->source_rect.bottom = effect->desc.height + effect->desc.y;
  }
  record->resolve_flags = flags;
  record->texture = texture;
  record->level = 0;
  record->slice = 0;
  record->unknown_52 = 0;
  g.ctx.fpscr.disableFlushMode();
  record->clear_z = 0.0f;
  record->clear_color[0] = 0;
  record->clear_color[1] = 0;
  record->clear_color[2] = 0;
  record->clear_color[3] = 255;
  record->color_format = kResolveColorFormat;
  record->target_index = target_index;
  record->depth_format = kResolveTextureFormat;
  return record;
}

// --- Recording: the effects' Record functions ---

constexpr uint32_t kEffectChunk = 5;       // A post effect's chunk header kind.
constexpr uint32_t kChunkEnd = 36;
constexpr uint32_t kDrawVertices = 19;     // Command 19: draw from vertices in the effect.
constexpr uint32_t kRectangleList = 8;     // Its primitive: a rectangle from three corners.
constexpr uint32_t kThreeVertices = (3u << 16) | sizeof(PostEffectVertex);  // Count, stride.
constexpr uint32_t kQuadShade = 0x41000000;  // 8.0 (0x82008790): the blur and star passes' shade.
constexpr uint32_t kResolveToSampler = 0xFFFFFFFD;  // RecordResolve's target index -3.

// The scene's command list and render queue (the render manager's scene, its slots 1 and 2).
uint8_t* RenderScene(Guest& g) {
  return At<uint8_t>(g.CallVirtual(At<uint8_t>(Word(game::kRenderManager)), game::RenderManagerSlots::kScene));
}
CommandList* SceneCommandList(Guest& g) {
  return At<CommandList>(g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kCommandList));
}

// The chunk handed to the render queue, sorted by `key` at depth 0.
void SubmitChunk(Guest& g, game::CommandChunkHeader* header, uint32_t key) {
  uint8_t* queue = At<uint8_t>(g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kRenderQueue));
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(queue, game::RenderQueueSlots::kSubmit, header, key);
}

// A chunk header (its chunk filled in when it's queued).
game::CommandChunkHeader* PutChunkHeader(Guest& g, CommandList* list) {
  game::CommandChunkHeader* header = At<game::CommandChunkHeader>(CommandListTake(g, list, 1));
  header->kind = kEffectChunk;
  header->link = 0;
  return header;
}

// A payload slot with its first word only.
void PutWord(Guest& g, CommandList* list, uint32_t value) { NextCommand(g, list)->command = value; }

// Command 10 with the boot texture's word (writable).
void PutBootTexture(Guest& g, CommandList* list) {
  PutCommand(g, list, 10, 1, 0);
  PutWord(g, list, Word(kBootTexture));
}

// Command 4: `count` textures, then a sampler and texture each (PutTexture).
void PutTextures(Guest& g, CommandList* list, uint32_t count) { PutCommand(g, list, 4, count, 0); }
void PutTexture(Guest& g, CommandList* list, uint32_t sampler, uint32_t texture) {
  PutState(g, list, sampler, texture);
}

// Commands 8 and 9: the shared vertex and pixel shaders of pair `pair` (each
// slot taken before its shader is looked up).
void PutShaders(Guest& g, CommandList* list, uint32_t pair) {
  PutCommand(g, list, 8, 1, 0);
  Command* vertex = NextCommand(g, list);
  vertex->command = game::SharedVertexShader(pair);
  PutCommand(g, list, 9, 1, 0);
  Command* pixel = NextCommand(g, list);
  pixel->command = game::SharedPixelShader(pair);
}

// Sampler 0 clamped (state 20, 16 and 24: two filters and the clamp) for the effects that blend one texture.
void PutSampler0(Guest& g, CommandList* list, uint32_t filter) {
  PutCommand(g, list, 2, 3, 0);
  PutSamplerState(g, list, 0, 20, filter);
  PutSamplerState(g, list, 0, 16, filter);
  PutSamplerState(g, list, 0, 24, 2);
}

// The quad's draw: command 19, then the primitive, its count and stride, and the vertices.
void PutDraw(Guest& g, CommandList* list, PostEffectVertex* quad) {
  PutCommand(g, list, kDrawVertices, 1, 0);
  PutCommand(g, list, kRectangleList, kThreeVertices, AddressOf(quad));
}

RenderTexture* TextureAt(uint32_t address) { return At<RenderTexture>(address); }
float Float(uint32_t bits) { return std::bit_cast<float>(bits); }
// A fused multiply-add rounded once to float.
float MultiplyAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }

// TextureEffect::Record (sub_82134188): the target resolved into its
// texture, then drawn over the screen through shader pair 7.
void RecordTextureEffect(Guest& g, PostEffect* effect) {
  StackFrame frame(g.ctx, 160);  // The original's frame, so callees' records sit where they did.
  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* header = PutChunkHeader(g, list);
  RecordResolve(g, effect, list, TextureAt(effect->resources[0])->header, 0, 0, false);
  PutCommand(g, list, 29, 1, 0);
  PutWord(g, list, 143);
  PutBootTexture(g, list);
  RecordBeginStates(g, list);
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(effect->resources[0])->header);
  PutSampler0(g, list, 1);
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 0);
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, kDefaultViewport);
  PutShaders(g, list, 7);
  const uint32_t height = At<game::DisplaySettings>(DeviceOutput(g))->height;
  const uint32_t width = At<game::DisplaySettings>(DeviceOutput(g))->width;
  PostEffectVertex* quad = AddQuad(g, effect, width, height, false, 1.0);
  PutDraw(g, list, quad);
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);
  SubmitChunk(g, header, effect->desc.sort_key);
  effect->reset = 0;
}

// ColorFilter::Record (sub_82133CC8): the effect's rectangle resolved into
// its texture and drawn back through shader pair 31 with its colors (c37 the
// color's inverse, c38 the strength from the first setting, c39 the second
// color) and two booleans.
void RecordColorFilter(Guest& g, ColorFilter* filter) {
  constexpr float kStrengthMax = 0.99f;    // 0x82002A08
  constexpr float kStrengthMin = -0.99f;   // 0x820087EC
  constexpr double kQuarterTurn = 0.7853981852531433;  // 0x82002CB8, pi / 4 as a float
  StackFrame frame(g.ctx, 224);
  PostEffect* effect = reinterpret_cast<PostEffect*>(filter);
  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* header = PutChunkHeader(g, list);
  RecordResolve(g, effect, list, TextureAt(effect->resources[0])->header, 0, 0, true);
  PutBootTexture(g, list);
  RecordBeginStates(g, list);
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(effect->resources[0])->header);
  PutSampler0(g, list, 0);
  g.ctx.fpscr.disableFlushMode();
  float strength = filter->settings[0];
  if (strength > kStrengthMax) {
    strength = kStrengthMax;
  } else if (!(strength >= kStrengthMin)) {
    strength = kStrengthMin;
  }
  const float slope = float(game::crt::Tan(g, kQuarterTurn));
  RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width))), double(float(uint32_t(effect->desc.height))));
  const f32_be inverse[4] = {1.0f / filter->color[0], 1.0f / filter->color[1], 1.0f / filter->color[2], 0.0f};
  RecordPixelConstants(g, list, inverse, 37, 1);
  const f32_be strengths[4] = {filter->settings[2], (strength + 1.0f) * slope, filter->settings[1], 0.0f};
  RecordPixelConstants(g, list, strengths, 38, 1);
  const f32_be second[4] = {filter->color2[0], filter->color2[1], filter->color2[2], 0.0f};
  RecordPixelConstants(g, list, second, 39, 1);
  RecordPixelBool(g, list, filter->unknown_8068, 0);
  RecordPixelBool(g, list, filter->unknown_8072, 1);
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 0);
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, kDefaultViewport);
  PutShaders(g, list, 31);
  PostEffectVertex* quad = AddQuad(g, effect, effect->desc.width, effect->desc.height, true, 1.0);
  PutDraw(g, list, quad);
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);
  SubmitChunk(g, header, effect->desc.sort_key);
  effect->reset = 0;
}

// TargetFilter::Record (sub_82134628): with flag 1 (camera pass 12 drawn)
// render target 4, with flag 2 (pass 11 drawn) target 3, drawn twice into
// the effect's surface and resolved back into it: shader pairs 24 and 25,
// or 28 and 29 with flag 2.
void RecordTargetFilter(Guest& g, PostEffect* effect) {
  constexpr uint32_t kFlagPass12 = 1;
  constexpr uint32_t kFlagPass11 = 2;
  StackFrame frame(g.ctx, 224);
  const game::CameraPass* passes = At<game::CameraPass>(game::kCameraPasses);
  uint32_t target_id;
  if ((effect->desc.flags & kFlagPass12) != 0) {
    if (passes[12].enabled == 0) {
      return;
    }
    target_id = 4;
  } else if ((effect->desc.flags & kFlagPass11) != 0) {
    if (passes[11].enabled == 0) {
      return;
    }
    target_id = 3;
  } else {
    return;
  }
  const uint32_t texture = game::CameraPassesRenderTarget(target_id);
  if (texture == 0) {
    return;
  }
  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* header = PutChunkHeader(g, list);
  RecordBeginStates(g, list);
  PutBootTexture(g, list);
  PutSampler0(g, list, 0);
  for (uint32_t pass = 0; pass < 2; pass++) {
    RecordTargets(g, list, effect->resources[0], 0);
    RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width))), double(float(uint32_t(effect->desc.height))));
    PutTextures(g, list, 1);
    PutTexture(g, list, 0, texture);
    const bool second_kind = (effect->desc.flags & kFlagPass11) != 0;
    PutShaders(g, list, pass == 0 ? (second_kind ? 28 : 24) : (second_kind ? 29 : 25));
    PutCommand(g, list, kDrawVertices, 1, 0);
    Command* draw = NextCommand(g, list);
    draw->command = kRectangleList;
    draw->count = kThreeVertices;
    draw->argument = AddressOf(AddQuad(g, effect, effect->desc.width, effect->desc.height, false, 1.0));
    RecordResolve(g, effect, list, texture, 0, 0, false);
  }
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);
  SubmitChunk(g, header, effect->desc.sort_key);
  effect->reset = 0;
}

// BlurEffect::Record (sub_821331B0): two chunks. The first only resolves the
// target into texture 1. The second resolves it into texture 0, draws that
// at half size into surface 0 (pair 27) and resolves it into texture 2, blurs
// texture 2 into itself (pair 26), then draws textures 1 and 2 together over
// the screen (pair 30: c35 the settings, c36 pass 0's near and far planes).
void RecordBlurEffect(Guest& g, BlurEffect* blur) {
  StackFrame frame(g.ctx, 288);
  PostEffect* effect = reinterpret_cast<PostEffect*>(blur);
  const float shade = Float(kQuadShade);
  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* first = PutChunkHeader(g, list);
  RecordResolve(g, effect, list, TextureAt(blur->textures[1])->header, 20, 0, false);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandChunkHeader* second = PutChunkHeader(g, list);
  PutCommand(g, list, 34, 1, 0);
  CommandListTake(g, list, 1);  // Command 34's payload, left as it is.
  RecordResolve(g, effect, list, TextureAt(blur->textures[0])->header, 0, kResolveToSampler, false);
  PutBootTexture(g, list);
  RecordBeginStates(g, list);
  PutSampler0(g, list, 1);
  RecordTargets(g, list, blur->surfaces[0], 0);
  const uint32_t half_width = effect->desc.width >> 1;
  RecordTexelSize(g, list, double(float(half_width)), double(float(uint32_t(effect->desc.height >> 1))));
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(blur->textures[0])->header);
  PutShaders(g, list, 27);
  PutDraw(g, list, AddQuad(g, effect, effect->desc.width >> 1, effect->desc.height >> 1, false, shade));
  RecordResolve(g, effect, list, TextureAt(blur->textures[2])->header, 0, kResolveToSampler, false);
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(blur->textures[2])->header);
  PutShaders(g, list, 26);
  PutCommand(g, list, kDrawVertices, 1, 0);
  Command* draw = NextCommand(g, list);
  draw->command = kRectangleList;
  draw->count = kThreeVertices;
  draw->argument = AddressOf(AddQuad(g, effect, effect->desc.width >> 1, effect->desc.height >> 1, false, shade));
  RecordResolve(g, effect, list, TextureAt(blur->textures[2])->header, 16, kResolveToSampler, false);
  game::SceneTargetRecordBoundTargets(g, AddressOf(list), 143u);  // SceneTarget::RecordBoundTargets
  PutTextures(g, list, 2);
  PutTexture(g, list, 0, TextureAt(blur->textures[1])->header);
  PutTexture(g, list, 1, TextureAt(blur->textures[2])->header);
  PutShaders(g, list, 30);
  RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width))), double(shade));
  PutCommand(g, list, 2, 9, 0);
  for (uint32_t sampler = 0; sampler < 3; sampler++) {
    PutSamplerState(g, list, sampler, 20, 0);
    PutSamplerState(g, list, sampler, 16, sampler == 0 ? 0 : 1);
    PutSamplerState(g, list, sampler, 24, 2);
  }
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 1);
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, 0x00010706);  // The viewport word for this draw.
  PutCommand(g, list, 1, 4, 0);
  for (uint32_t state : {312u, 316u, 320u, 324u}) {
    PutState(g, list, state, 1);
  }
  const game::CameraPass* pass = At<game::CameraPass>(game::kCameraPasses);
  const f32_be settings[4] = {blur->settings[0], blur->settings[1], blur->settings[2], shade};
  const float near_plane = pass->near_plane;
  const float far_plane = pass->far_plane;
  RecordPixelConstants(g, list, settings, 35, 1);
  const f32_be planes[4] = {near_plane, far_plane, far_plane - near_plane, far_plane * near_plane};
  RecordPixelConstants(g, list, planes, 36, 1);
  PutDraw(g, list, AddQuad(g, effect, effect->desc.width, effect->desc.height, false, 1.0));
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);
  SubmitChunk(g, second, effect->desc.sort_key);
  SubmitChunk(g, first, effect->desc.sort_key_2);
  effect->reset = 0;
}

// Glow::RecordStarPass (sub_82132B38): one pass of a star line: `taps`
// samples of `source` (texture 0) at offsets i x (step_u, step_v) in texels,
// each weighted by its color times base ^ (i exponent_step) times
// (pass + 1) / 2; a tap 0.9 texels or more off center on either axis has
// its offsets and weight zeroed (as the code has it). Drawn at a quarter
// size (pair 17) and resolved into `target`.
// The 16 offsets (c0) and weights (c16) are built on the original's frame
// and copied whole: the taps past `taps` and the offsets' z are the frame's.
void GlowRecordStarPass(Guest& g, Glow* glow, uint32_t source, uint32_t taps, const Vector* colors, uint32_t pass,
                        double base, double exponent_step, double step_u, double step_v, uint32_t target) {
  constexpr uint32_t kFrameBytes = 768;
  constexpr uint32_t kOffsetsAt = 112;
  constexpr uint32_t kWeightsAt = 368;
  constexpr uint32_t kTaps = 16;
  constexpr float kNearCenter = 0.9f;  // 0x82002A04
  StackFrame frame(g.ctx, kFrameBytes);
  PostEffect* effect = reinterpret_cast<PostEffect*>(glow);
  Vector* offsets = At<Vector>(frame.Local(kOffsetsAt));
  Vector* weights = At<Vector>(frame.Local(kWeightsAt));
  CommandList* list = SceneCommandList(g);
  g.ctx.fpscr.disableFlushMode();
  for (uint32_t i = 0; i < kTaps; i++) {
    offsets[i].w = 1.0f;
  }
  for (uint32_t i = 0; i < kTaps; i++) {
    weights[i].w = 1.0f;
  }
  if (taps != 0) {
    const float pass_scale = float(pass) + 1.0f;
    for (uint32_t i = 0; i < taps; i++) {
      const float tap = float(i);
      const float exponent = float(double(tap) * exponent_step);
      const float falloff = float(game::crt::Pow(g, base, double(exponent)));
      g.ctx.fpscr.disableFlushMode();
      const float u = float(double(tap) * step_u);
      const float v = float(double(tap) * step_v);
      offsets[i].x = u;
      offsets[i].y = v;
      const Vector& color = colors[i];
      weights[i] = Vector{color.x * falloff * pass_scale * 0.5f, color.y * falloff * pass_scale * 0.5f,
                          color.z * falloff * pass_scale * 0.5f, 1.0f};
      if (!(std::fabs(u) < kNearCenter) || !(std::fabs(v) < kNearCenter)) {
        weights[i].x = weights[i].x * 0.0f;
        offsets[i].x = 0.0f;
        offsets[i].y = 0.0f;
        weights[i].z = weights[i].z * 0.0f;
        weights[i].y = weights[i].y * 0.0f;
      }
    }
  }
  PutCommand(g, list, 7, kTaps, 0x01010010);  // Pixel constants c0 on, 16 of them.
  renderer::Memcpy(g, CommandListTake(g, list, kTaps), AddressOf(offsets),
                   kTaps * uint32_t(sizeof(Vector)));  // memcpy
  PutCommand(g, list, 7, kTaps, 0x01011010);  // c16 on.
  renderer::Memcpy(g, CommandListTake(g, list, kTaps), AddressOf(weights),
                   kTaps * uint32_t(sizeof(Vector)));  // memcpy
  PutTextures(g, list, 1);
  Command* texture = NextCommand(g, list);  // Its third word is left as it is.
  texture->command = 0;
  texture->count = source;
  PutShaders(g, list, 17);
  PutCommand(g, list, kDrawVertices, 1, 0);
  Command* draw = NextCommand(g, list);
  draw->command = kRectangleList;
  draw->count = kThreeVertices;
  draw->argument =
      AddressOf(AddQuad(g, effect, effect->desc.width >> 2, effect->desc.height >> 2, false, Float(kQuadShade)));
  RecordResolve(g, effect, list, target, 256, kResolveToSampler, false);
}

// MotionBlur::Record (sub_82134EC8, vtable slot 0; src/hooks/post_effects.cpp
// wraps it): three chunks. The first puts the last view-projection into vertex
// constants c100-c103 (the one before it when the effect has no history this
// frame); then, with history and the camera pass drawn, that becomes the one
// before and the pass's is taken. The second clears the blur's surface (gray,
// alpha 0x80) and draws the velocities into it (pair 32). The third resolves
// it into texture 0, the target into texture 1, and blends the two over the
// effect's rectangle (pair 33: c40 settings 0-2 and 8, c41 the last setting
// squared over the width squared).
// The first chunk is queued with a header taken before the chunk opens, which
// is left as the list held it; the header written inside the chunk is never
// queued (as the game has it).
void RecordMotionBlur(Guest& g, MotionBlur* blur) {
  StackFrame frame(g.ctx, 288);  // The original's frame, so callees' records sit where they did.
  PostEffect* effect = reinterpret_cast<PostEffect*>(blur);
  const bool history = effect->updated != 0 && effect->no_history == 0;

  // Each step of the first chunk asks the render manager for the list again.
  game::CommandChunkHeader* constants =
      At<game::CommandChunkHeader>(CommandListTake(g, SceneCommandList(g), 1));
  game::CommandListOpenChunk(g, SceneCommandList(g));
  PutChunkHeader(g, SceneCommandList(g));
  PutCommand(g, SceneCommandList(g), 7, 4, 0x00016404);  // Vertex constants c100, four of them.
  game::MatrixCopy(g, At<game::Matrix>(CommandListTake(g, SceneCommandList(g), 4)),
                   history ? &blur->view_projection : &blur->previous_view_projection);
  PutCommand(g, SceneCommandList(g), kChunkEnd, 0, 0);
  game::CommandListCloseChunk(SceneCommandList(g));

  if (history) {
    const game::CameraPass* pass = At<game::CameraPass>(
        game::kCameraPasses + effect->desc.camera_pass * uint32_t(sizeof(game::CameraPass)));
    if (pass->enabled != 0) {
      game::MatrixCopy(g, &blur->previous_view_projection, &blur->view_projection);
      game::MatrixCopy(g, &blur->view_projection, &pass->view_projection);
    }
  }

  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* velocities = PutChunkHeader(g, list);
  RecordTargets(g, list, blur->surfaces[0], blur->surfaces[1]);
  PutCommand(g, list, 1, 3, 0);
  PutState(g, list, 40, 1);
  PutState(g, list, 48, 1);
  PutState(g, list, 44, 6);
  PutCommand(g, list, 26, 1, 0);
  game::ClearItem* clear =
      At<game::ClearItem>(CommandListTakeBytes(g, list, uint32_t(sizeof(game::ClearItem)), false));
  clear->z = 0.0f;
  clear->stencil = 0;
  clear->color = 0x80808000;
  clear->rect_count = 0;
  clear->flags = 49;
  clear->unknown_0 = 0;
  PutShaders(g, list, 32);
  PutCommand(g, list, kChunkEnd, 0, 0);

  game::CommandChunkHeader* resolve = PutChunkHeader(g, list);
  RecordResolve(g, effect, list, TextureAt(blur->textures[0])->header, 0, 0, false);
  PutCommand(g, list, kChunkEnd, 0, 0);

  game::CommandChunkHeader* blend = PutChunkHeader(g, list);
  RecordResolve(g, effect, list, TextureAt(blur->textures[1])->header, 0, kResolveToSampler, true);
  PutBootTexture(g, list);
  RecordBeginStates(g, list);
  PutCommand(g, list, 1, 5, 0);
  PutState(g, list, 60, 1);
  for (uint32_t state : {312u, 316u, 320u, 324u}) {
    PutState(g, list, state, 1);
  }
  PutTextures(g, list, 2);
  PutTexture(g, list, 0, TextureAt(blur->textures[1])->header);
  PutTexture(g, list, 1, TextureAt(blur->textures[0])->header);
  PutCommand(g, list, 2, 8, 0);
  PutSamplerState(g, list, 0, 0, 2);
  PutSamplerState(g, list, 0, 4, 2);
  for (uint32_t sampler = 0; sampler < 2; sampler++) {
    PutSamplerState(g, list, sampler, 20, 1);
    PutSamplerState(g, list, sampler, 16, 1);
    PutSamplerState(g, list, sampler, 24, 2);
  }
  g.ctx.fpscr.disableFlushMode();
  const float shade = Float(kQuadShade);
  const f32_be settings[4] = {blur->settings[0], blur->settings[1], blur->settings[2], shade};
  RecordPixelConstants(g, list, settings, 40, 1);
  const float last = blur->settings[3];
  const float width = float(uint32_t(effect->desc.width));
  const float texel = 1.0f / width;
  const f32_be scale[4] = {texel * texel * last * last, 0.0f, 0.0f, 0.0f};
  RecordPixelConstants(g, list, scale, 41, 1);
  RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width))),
                  double(float(uint32_t(effect->desc.height))));
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, 0x00010706);  // The viewport word for this draw.
  PutShaders(g, list, 33);
  PutCommand(g, list, kDrawVertices, 1, 0);
  Command* draw = NextCommand(g, list);
  draw->command = kRectangleList;
  draw->count = kThreeVertices;
  draw->argument = AddressOf(AddQuad(g, effect, effect->desc.width, effect->desc.height, true, 1.0));
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);

  SubmitChunk(g, constants, effect->desc.sort_key_2 - 2);
  SubmitChunk(g, velocities, effect->desc.sort_key_2 - 2);
  SubmitChunk(g, resolve, effect->desc.sort_key_2);
  SubmitChunk(g, blend, effect->desc.sort_key);
  effect->reset = 0;
}

// The quad's draw with the slot taken before the quad is added (as the
// Record functions below do it).
void PutDrawOfQuad(Guest& g, CommandList* list, PostEffect* effect, uint32_t width, uint32_t height,
                   bool at_origin, double shade) {
  PutCommand(g, list, kDrawVertices, 1, 0);
  Command* draw = NextCommand(g, list);
  draw->command = kRectangleList;
  draw->count = kThreeVertices;
  draw->argument = AddressOf(AddQuad(g, effect, width, height, at_origin, shade));
}

// Glow::RecordStars (sub_82135A80): the star streaks. The quarter-size
// target is cleared to black; the star's colors are blended toward 0.63 for
// two passes (by 0.5 and 1, then the glare's sixth setting) into 16 colors;
// with the camera pass drawn, the camera's facing on the ground plane gives
// an angle (from z toward x) the lines turn with. Each line draws its passes
// (Glow::RecordStarPass, 8 taps; the first from the history texture, the
// rest from the line's own texture, each pass's steps 8 times the last), then
// the lines' textures are summed into texture 8 (pair 18), which is blurred
// twice in place (pairs 23 and 22).
// The colors are built on the original's frame at its offsets: a line with
// three or more passes reads colors past the 16 (the frame's own words).
void GlowRecordStars(Guest& g, Glow* glow) {
  constexpr uint32_t kFrameBytes = 672;
  constexpr uint32_t kFacingAt = 128;
  constexpr uint32_t kInverseViewAt = 144;
  constexpr uint32_t kColorsAt = 208;
  constexpr uint32_t kColors = 16;
  constexpr uint32_t kPassColors = 8;
  constexpr uint32_t kTaps = 8;
  constexpr double kSpreadAngle = std::bit_cast<double>(0x3FD921FB60000000ull);  // 0x82008868, pi / 8 as a float
  constexpr float kGray = 0.63f;           // 0x82008864
  constexpr float kHalf = 0.5f;            // 0x82001BDC
  constexpr float kFullTurn = 6.28318548f;  // 0x82001F80
  constexpr float kSpreadBias = 0.1f;      // 0x82001F94
  constexpr float kSpreadPixels = 280.0f;  // 0x82008860
  constexpr float kSpreadScale = 1.2f;     // 0x820029AC
  StackFrame frame(g.ctx, kFrameBytes);
  PostEffect* effect = reinterpret_cast<PostEffect*>(glow);
  StarDef* star = &glow->glare.star;
  CommandList* list = SceneCommandList(g);
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 0);
  PutCommand(g, list, 26, 1, 0);
  game::ClearItem* clear =
      At<game::ClearItem>(CommandListTakeBytes(g, list, uint32_t(sizeof(game::ClearItem)), false));
  clear->flags = 1;
  clear->stencil = 0;
  clear->rect_count = 0;
  clear->unknown_0 = 0;
  g.ctx.fpscr.disableFlushMode();
  clear->z = 0.0f;
  clear->color = 0xFF000000;
  const float spread = float(game::crt::ArcTan(g, kSpreadAngle));
  g.ctx.fpscr.disableFlushMode();

  Vector* colors = At<Vector>(frame.Local(kColorsAt));
  for (uint32_t i = 0; i < kColors; i++) {
    colors[i].w = 1.0f;
  }
  const float strength = glow->glare.settings[6];
  const float width = float(uint32_t(effect->desc.width));
  const float height = float(uint32_t(effect->desc.height));
  for (uint32_t round = 0; round < 2; round++) {
    const float toward_gray = float(round + 1) * kHalf;
    for (uint32_t i = 0; i < kPassColors; i++) {
      const Vector source = star->colors[i];
      Vector& color = colors[round * kPassColors + i];
      color.w = 1.0f;
      const float x = MultiplyAdd(kGray - source.x, toward_gray, source.x);
      const float y = MultiplyAdd(kGray - source.y, toward_gray, source.y);
      const float z = MultiplyAdd(kGray - source.z, toward_gray, source.z);
      color.x = MultiplyAdd(x - kGray, strength, kGray);
      color.y = MultiplyAdd(y - kGray, strength, kGray);
      color.z = MultiplyAdd(z - kGray, strength, kGray);
    }
  }

  // The camera's facing: its view's inverse turns z forward; flattened onto
  // the ground and normalized, its angle from z toward x (0 to a full turn).
  float facing_angle = 0.0f;
  const game::CameraPass* pass = At<game::CameraPass>(
      game::kCameraPasses + effect->desc.camera_pass * uint32_t(sizeof(game::CameraPass)));
  if (pass->enabled != 0) {
    game::Matrix* inverse_view = At<game::Matrix>(frame.Local(kInverseViewAt));
    Vector* facing = At<Vector>(frame.Local(kFacingAt));
    inverse_view->right.w = 1.0f;
    inverse_view->up.w = 1.0f;
    inverse_view->forward.w = 1.0f;
    inverse_view->position.w = 1.0f;
    *facing = Vector{0.0f, 0.0f, 1.0f, 0.0f};
    game::MatrixInverse(g, inverse_view, &pass->view);
    game::VectorTransform(g, facing, inverse_view, facing);
    g.ctx.fpscr.disableFlushMode();
    facing->y = 0.0f;
    game::vu::VectorFloats(g);
    const game::vu::Vec ground = game::vu::Normalize(game::vu::Load(*facing));
    game::vu::Store(*facing, ground);
    const float across = game::vu::X(game::vu::Dot3(ground, game::vu::Make(1.0f, 0.0f, 0.0f, 0.0f)));
    const float forward = game::vu::X(game::vu::Dot3(ground, game::vu::Make(0.0f, 0.0f, 1.0f, 0.0f)));
    const float angle = float(game::crt::ArcCos(g, double(across)));
    g.ctx.fpscr.disableFlushMode();
    facing_angle = forward < 0.0f ? kFullTurn - angle : angle;
  }

  const float turn = (float(glow->glare.settings[5]) + float(star->unknown_100)) + facing_angle;
  if (star->count != 0) {
    const float sizes = height + width;
    const float per_width = 1.0f / width;
    const float per_height = 1.0f / height;
    const float exponent_step = (((spread + kSpreadBias) * kSpreadPixels) / sizes) * kSpreadScale;
    for (uint32_t line_index = 0; line_index < star->count; line_index++) {
      const StarDef::Line line = *Element<StarDef::Line>(AddressOf(star->lines), line_index);
      const float length = glow->settings[Glow::kStarLength];
      const float falloff = glow->settings[Glow::kStarFalloff];
      const float angle = float(line.angle) + turn;
      const float sine = float(game::crt::Sin(g, double(angle)));
      g.ctx.fpscr.disableFlushMode();
      float step_u = (sine * per_width) * length;
      const float cosine = float(game::crt::Cos(g, double(angle)));
      g.ctx.fpscr.disableFlushMode();
      float step_v = (cosine * per_height) * length;
      float step = exponent_step;
      const uint32_t passes = line.unknown_0;
      for (uint32_t i = 0; i < passes; i++) {
        const uint32_t line_texture =
            *Element<u32_be>(AddressOf(glow->textures), Glow::kFirstLineTexture + line_index);
        const uint32_t source = i == 0 ? uint32_t(glow->textures[Glow::kHistoryTexture]) : line_texture;
        const uint32_t pass_colors = frame.Local(kColorsAt) + ((passes - i - 1) << 7);
        GlowRecordStarPass(g, glow, TextureAt(source)->header, kTaps, At<Vector>(pass_colors), i,
                           double(falloff), double(step), double(step_u), double(step_v),
                           TextureAt(line_texture)->header);
        g.ctx.fpscr.disableFlushMode();
        const float scale = Float(kQuadShade);
        step_u = step_u * scale;
        step_v = step_v * scale;
        step = step * scale;
      }
    }
  }

  // The lines' textures summed into texture 8, then blurred twice in place.
  PutCommand(g, list, 2, 5, 0);
  for (uint32_t sampler = 0; sampler < 5; sampler++) {
    PutSamplerState(g, list, sampler, 16, 1);
  }
  PutTextures(g, list, 4);
  for (uint32_t i = 0; i < 4; i++) {
    PutTexture(g, list, i, TextureAt(glow->textures[Glow::kFirstLineTexture + i])->header);
  }
  PutShaders(g, list, 18);
  const uint32_t quarter_width = effect->desc.width >> 2;
  const uint32_t quarter_height = effect->desc.height >> 2;
  PutDrawOfQuad(g, list, effect, quarter_width, quarter_height, false, Float(kQuadShade));
  RecordResolve(g, effect, list, TextureAt(glow->textures[8])->header, 0, 0, false);
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(glow->textures[8])->header);
  PutSampler0(g, list, 1);
  PutShaders(g, list, 23);
  RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width >> 2))),
                  double(float(uint32_t(effect->desc.height >> 2))));
  PutDrawOfQuad(g, list, effect, effect->desc.width >> 2, effect->desc.height >> 2, false, 1.0);
  RecordResolve(g, effect, list, TextureAt(glow->textures[8])->header, 0, 0, false);
  PutShaders(g, list, 22);
  PutDrawOfQuad(g, list, effect, effect->desc.width >> 2, effect->desc.height >> 2, false, 1.0);
  RecordResolve(g, effect, list, TextureAt(glow->textures[8])->header, 0, 0, false);
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 1);
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, 0x00010101);  // The viewport word for this draw.
}

// Glow::Record (sub_821364B0, vtable slot 0; src/hooks/post_effects.cpp wraps
// it): one chunk. The target resolved into texture 0, drawn at a quarter size
// into target 0 twice (pair 10: c34 settings 2 and 3, c33 setting 1 then 0
// with the strength, 5 and 10), the second cross-faded with the last frame's
// (texture 14, alpha the history weight, 0 on a reset frame), which is then
// kept (resolved into texture 14) when the effect has history; then the stars
// (Glow::RecordStars) and the bloom over the screen (pair 21: textures 0, 13
// and 8).
void RecordGlow(Guest& g, Glow* glow) {
  StackFrame frame(g.ctx, 272);  // The original's frame, so callees' records sit where they did.
  PostEffect* effect = reinterpret_cast<PostEffect*>(glow);
  const float shade = Float(kQuadShade);
  CommandList* list = SceneCommandList(g);
  game::CommandListOpenChunk(g, list);
  game::CommandChunkHeader* header = PutChunkHeader(g, list);
  RecordBeginStates(g, list);
  RecordResolve(g, effect, list, TextureAt(glow->textures[0])->header, 0, kResolveToSampler, true);
  PutCommand(g, list, 1, 1, 0);
  PutState(g, list, 60, 0);
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, kDefaultViewport);
  g.ctx.fpscr.disableFlushMode();
  const f32_be thresholds[4] = {glow->settings[2], glow->settings[3], 0.0f, 0.0f};
  RecordPixelConstants(g, list, thresholds, 34, 1);
  RecordTargets(g, list, glow->targets[0], 0);
  PutBootTexture(g, list);

  // Twice: the bright parts at a quarter size (c33's x setting 1, then 0).
  for (int draw = 0; draw < 2; draw++) {
    PutTextures(g, list, 1);
    PutTexture(g, list, 0, TextureAt(glow->textures[0])->header);
    if (draw == 0) {
      PutCommand(g, list, 2, 6, 0);
      for (uint32_t sampler = 0; sampler < 2; sampler++) {
        PutSamplerState(g, list, sampler, 20, 1);
        PutSamplerState(g, list, sampler, 16, 1);
        PutSamplerState(g, list, sampler, 24, 2);
      }
    }
    PutShaders(g, list, 10);
    RecordTexelSize(g, list, double(float(uint32_t(effect->desc.width))),
                    double(float(uint32_t(effect->desc.height))));
    g.ctx.fpscr.disableFlushMode();
    const f32_be pass[4] = {glow->settings[draw == 0 ? 1 : 0], glow->settings[Glow::kStrength],
                            glow->settings[5], glow->settings[10]};
    RecordPixelConstants(g, list, pass, 33, 1);
    PutDrawOfQuad(g, list, effect, effect->desc.width >> 2, effect->desc.height >> 2, false, shade);
  }

  // The last frame's bloom blended over it.
  PutTextures(g, list, 1);
  PutTexture(g, list, 0, TextureAt(glow->textures[Glow::kHistoryTexture])->header);
  PutCommand(g, list, 1, 5, 0);
  PutState(g, list, 60, 1);
  for (uint32_t state : {312u, 316u, 320u, 324u}) {
    PutState(g, list, state, 1);
  }
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, 0x00010706);  // The viewport word for this draw.
  PutShaders(g, list, 7);
  PostEffectVertex* quad =
      AddQuad(g, effect, effect->desc.width >> 2, effect->desc.height >> 2, false, 1.0);
  g.ctx.fpscr.disableFlushMode();
  for (int i = 0; i < 3; i++) {
    quad[i].color[0] = shade;
    quad[i].color[1] = shade;
    quad[i].color[2] = shade;
    quad[i].color[3] = effect->reset != 0 ? 0.0f : float(glow->settings[Glow::kHistoryWeight]);
  }
  PutCommand(g, list, kDrawVertices, 1, 0);
  PutCommand(g, list, kRectangleList, kThreeVertices, AddressOf(quad));
  PutCommand(g, list, 1, 5, 0);
  PutState(g, list, 60, 0);
  for (uint32_t state : {312u, 316u, 320u, 324u}) {
    PutState(g, list, state, 0);
  }
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, kDefaultViewport);
  if (effect->updated != 0 && effect->no_history == 0) {
    RecordResolve(g, effect, list, TextureAt(glow->textures[Glow::kHistoryTexture])->header, 0,
                  kResolveToSampler, false);
  }

  GlowRecordStars(g, glow);
  game::SceneTargetRecordBoundTargets(g, AddressOf(list), 143u);  // SceneTarget::RecordBoundTargets
  PutCommand(g, list, 3, 1, 0);
  PutState(g, list, 0, kDefaultViewport);
  PutCommand(g, list, 2, 1, 0);
  PutSamplerState(g, list, 2, 16, 1);
  PutTextures(g, list, 3);
  PutTexture(g, list, 0, TextureAt(glow->textures[0])->header);
  PutTexture(g, list, 1, TextureAt(glow->textures[13])->header);
  PutTexture(g, list, 2, TextureAt(glow->textures[8])->header);
  PutShaders(g, list, 21);
  PutDrawOfQuad(g, list, effect, effect->desc.width, effect->desc.height, true, shade);
  RecordEndStates(g, list);
  PutCommand(g, list, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(list);
  SubmitChunk(g, header, effect->desc.sort_key);
  effect->reset = 0;
}

}  // namespace

#define SBX_POST_EFFECTS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// StarDef::Init: r3 the star, r4 the count, r5 the lines' word, f1 and f2
// the lines' values, f4 and r10 its own; 0 in r3.
extern "C" GUEST_FUNC(sub_8212D7E8) {
  SBX_POST_EFFECTS_FALLBACK(sub_8212D7E8)
  InitStar(At<StarDef>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, ctx.f2.f64, ctx.f4.f64,
           ctx.r10.u32);
  ctx.r3.u64 = 0;
}

// GlareDef::Init: r3 the glare, r4 its index; 0 in r3.
extern "C" GUEST_FUNC(sub_8212D9E0) {
  SBX_POST_EFFECTS_FALLBACK(sub_8212D9E0)
  InitGlare(At<GlareDef>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = 0;
}

// GlareDef::GlareDef
extern "C" GUEST_FUNC(sub_8212DAC8) {
  SBX_POST_EFFECTS_FALLBACK(sub_8212DAC8)
  ConstructGlareDef(At<GlareDef>(ctx.r3.u32));
}

// RenderTexture::Release
extern "C" GUEST_FUNC(sub_82131C30) {
  SBX_POST_EFFECTS_FALLBACK(sub_82131C30)
  ReleaseRenderTexture(g, At<RenderTexture>(ctx.r3.u32));
}

// RenderTexture::Create
extern "C" GUEST_FUNC(sub_82131C90) {
  SBX_POST_EFFECTS_FALLBACK(sub_82131C90)
  ctx.r3.u64 = CreateRenderTexture(g, At<RenderTexture>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                   ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32)
                   ? 1
                   : 0;
}

// RenderTextures::Acquire
extern "C" GUEST_FUNC(sub_82131D50) {
  SBX_POST_EFFECTS_FALLBACK(sub_82131D50)
  ctx.r3.u64 = AddressOf(AcquireRenderTexture(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                              ctx.r7.u32, ctx.r8.u32));
}

// RenderTextures::Release: r3 the slot.
extern "C" GUEST_FUNC(sub_82131EB0) {
  SBX_POST_EFFECTS_FALLBACK(sub_82131EB0)
  ReleaseTexture(g, At<u32_be>(ctx.r3.u32));
}

// PostEffects::MarkUpdated
void game::PostEffectsMarkUpdated() { MarkUpdated(); }

extern "C" GUEST_FUNC(sub_821324E0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821324E0)
  game::PostEffectsMarkUpdated();
}

// PostEffects::ToggleNoHistory
void game::PostEffectsToggleNoHistory() { ToggleNoHistory(); }

extern "C" GUEST_FUNC(sub_82132510) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132510)
  game::PostEffectsToggleNoHistory();
}

// PostEffects::DestroyRace
void game::PostEffectsDestroyRace(Guest& g) { DestroyRace(g); }

extern "C" GUEST_FUNC(sub_82132548) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132548)
  game::PostEffectsDestroyRace(g);
}

void game::PostEffectsRecord(Guest& g) { RecordEffects(g); }

uint32_t game::PostEffectsGet(uint32_t index) { return GetEffect(index); }

// TextureEffect::TextureEffect: r4 the description; r3 the effect.
extern "C" GUEST_FUNC(sub_821325E8) {
  SBX_POST_EFFECTS_FALLBACK(sub_821325E8)
  const uint32_t effect = ctx.r3.u32;
  ConstructTextureEffect(g, At<PostEffect>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// TextureEffect's deleting destructor: r4 the flags; r3 the effect.
extern "C" GUEST_FUNC(sub_82132688) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132688)
  PostEffect* effect = At<PostEffect>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  DestroyTextureEffect(g, effect);
  DeleteIfFlagged(g, effect, flags);
  ctx.r3.u64 = AddressOf(effect);
}

// PostEffect's deleting destructor: r4 the flags; r3 the effect.
extern "C" GUEST_FUNC(sub_821326F0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821326F0)
  PostEffect* effect = At<PostEffect>(ctx.r3.u32);
  effect->vtable = kPostEffectVtable;
  DeleteIfFlagged(g, effect, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(effect);
}

// PostEffect::ReleaseSurface: r3 the slot.
extern "C" GUEST_FUNC(sub_82132738) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132738)
  ReleaseTarget(g, At<u32_be>(ctx.r3.u32));
}

// BlurEffect::BlurEffect: r4 the description; r3 the effect.
extern "C" GUEST_FUNC(sub_82132EE8) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132EE8)
  const uint32_t effect = ctx.r3.u32;
  ConstructBlurEffect(g, At<BlurEffect>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// Four floats at +8096 (BlurEffect's settings, ColorFilter's second color):
// one body in both classes' tables (BlurEffect slots 2 and 3, ColorFilter
// slots 5 and 10), so an untyped view.
struct FloatsAt8096 {
  uint8_t unknown_0[8096];
  f32_be values[4];
};

// SetFloats8096: f1 to f3 (the fourth 0).
extern "C" GUEST_FUNC(sub_821330F0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821330F0)
  FloatsAt8096* object = At<FloatsAt8096>(ctx.r3.u32);
  object->values[0] = float(ctx.f1.f64);
  object->values[1] = float(ctx.f2.f64);
  object->values[2] = float(ctx.f3.f64);
  object->values[3] = 0.0f;
}

// GetFloats8096: the first three into r4, r5 and r6.
extern "C" GUEST_FUNC(sub_82133110) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133110)
  FloatsAt8096* object = At<FloatsAt8096>(ctx.r3.u32);
  *At<f32_be>(ctx.r4.u32) = QuietNaN(object->values[0]);
  *At<f32_be>(ctx.r5.u32) = QuietNaN(object->values[1]);
  *At<f32_be>(ctx.r6.u32) = QuietNaN(object->values[2]);
}

// BlurEffect::~BlurEffect
extern "C" GUEST_FUNC(sub_82133130) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133130)
  DestroyBlurEffect(g, At<BlurEffect>(ctx.r3.u32));
}

// ColorFilter::ColorFilter: r4 the description; r3 the filter.
extern "C" GUEST_FUNC(sub_82133B20) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133B20)
  const uint32_t effect = ctx.r3.u32;
  ConstructColorFilter(g, At<ColorFilter>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// ColorFilter's word setters (r4).
extern "C" GUEST_FUNC(sub_82133C00) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133C00)
  At<ColorFilter>(ctx.r3.u32)->unknown_8068 = ctx.r4.u32;
}
extern "C" GUEST_FUNC(sub_82133C08) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133C08)
  At<ColorFilter>(ctx.r3.u32)->unknown_8072 = ctx.r4.u32;
}

// ColorFilter::SetColor: f1 to f3 (the fourth 0).
extern "C" GUEST_FUNC(sub_82133C10) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133C10)
  ColorFilter* filter = At<ColorFilter>(ctx.r3.u32);
  filter->color[0] = float(ctx.f1.f64);
  filter->color[1] = float(ctx.f2.f64);
  filter->color[2] = float(ctx.f3.f64);
  filter->color[3] = 0.0f;
}

// ColorFilter's settings setters (f1).
#define SBX_COLOR_FILTER_SET(name, index)                         \
  extern "C" GUEST_FUNC(name) {                                   \
    SBX_POST_EFFECTS_FALLBACK(name)                               \
    At<ColorFilter>(ctx.r3.u32)->settings[index] = float(ctx.f1.f64); \
  }

SBX_COLOR_FILTER_SET(sub_82133C30, 0)
SBX_COLOR_FILTER_SET(sub_82133C38, 1)
SBX_COLOR_FILTER_SET(sub_82133C40, 2)

#undef SBX_COLOR_FILTER_SET

// ColorFilter::GetColor: into r4, r5 and r6.
extern "C" GUEST_FUNC(sub_82133C48) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133C48)
  ColorFilter* filter = At<ColorFilter>(ctx.r3.u32);
  *At<f32_be>(ctx.r4.u32) = QuietNaN(filter->color[0]);
  *At<f32_be>(ctx.r5.u32) = QuietNaN(filter->color[1]);
  *At<f32_be>(ctx.r6.u32) = QuietNaN(filter->color[2]);
}

// ColorFilter::~ColorFilter
extern "C" GUEST_FUNC(sub_82133C80) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133C80)
  DestroyColorFilter(g, At<ColorFilter>(ctx.r3.u32));
}

// TargetFilter::TargetFilter: r4 the description; r3 the filter.
extern "C" GUEST_FUNC(sub_82134580) {
  SBX_POST_EFFECTS_FALLBACK(sub_82134580)
  const uint32_t effect = ctx.r3.u32;
  ConstructTargetFilter(g, At<PostEffect>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// MotionBlur::MotionBlur: r4 the description; r3 the effect.
extern "C" GUEST_FUNC(sub_82134C08) {
  SBX_POST_EFFECTS_FALLBACK(sub_82134C08)
  const uint32_t effect = ctx.r3.u32;
  ConstructMotionBlur(g, At<MotionBlur>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// MotionBlur::~MotionBlur
extern "C" GUEST_FUNC(sub_82134E68) {
  SBX_POST_EFFECTS_FALLBACK(sub_82134E68)
  DestroyMotionBlur(g, At<MotionBlur>(ctx.r3.u32));
}

// Glow::~Glow
extern "C" GUEST_FUNC(sub_82135908) {
  SBX_POST_EFFECTS_FALLBACK(sub_82135908)
  DestroyGlow(g, At<Glow>(ctx.r3.u32));
}

// The post effect with one render target (vtable 0x820087F0): its deleting
// destructor. r4 the flags; return r3.
extern "C" GUEST_FUNC(sub_821358A0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821358A0)
  constexpr uint32_t kVtable = 0x820087F0;
  PostEffect* effect = At<PostEffect>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  StackFrame frame(g.ctx, 112);
  effect->vtable = kVtable;
  ReleaseTarget(g, &effect->resources[0]);
  effect->vtable = kPostEffectVtable;
  DeleteIfFlagged(g, effect, flags);
  ctx.r3.u64 = AddressOf(effect);
}

// The deleting destructors of BlurEffect, ColorFilter, MotionBlur and Glow:
// the destructor, then freed when r4 & 1; r3 the effect.
#define SBX_POST_EFFECT_DELETE(name, Type, destructor) \
  extern "C" GUEST_FUNC(name) {                        \
    SBX_POST_EFFECTS_FALLBACK(name)                    \
    Type* effect = At<Type>(ctx.r3.u32);               \
    const uint32_t flags = ctx.r4.u32;                 \
    StackFrame frame(g.ctx, 112);                      \
    destructor(g, effect);                             \
    DeleteIfFlagged(g, effect, flags);                 \
    ctx.r3.u64 = AddressOf(effect);                    \
  }

SBX_POST_EFFECT_DELETE(sub_82136FF8, BlurEffect, DestroyBlurEffect)
SBX_POST_EFFECT_DELETE(sub_82137048, ColorFilter, DestroyColorFilter)
SBX_POST_EFFECT_DELETE(sub_82137098, MotionBlur, DestroyMotionBlur)
SBX_POST_EFFECT_DELETE(sub_821374A0, Glow, DestroyGlow)

#undef SBX_POST_EFFECT_DELETE

// Glow::Glow: r4 the description; r3 the effect.
extern "C" GUEST_FUNC(sub_821370E8) {
  SBX_POST_EFFECTS_FALLBACK(sub_821370E8)
  const uint32_t effect = ctx.r3.u32;
  ConstructGlow(g, At<Glow>(effect), At<PostEffectDesc>(ctx.r4.u32));
  ctx.r3.u64 = effect;
}

// PostEffects::Create: the device (0: held here), the effect.
void game::PostEffectsCreate(Guest& g, uint32_t device, uint32_t effect) {
  CreateEffect(g, device, effect);
}

extern "C" GUEST_FUNC(sub_821374F0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821374F0)
  game::PostEffectsCreate(g, ctx.r3.u32, ctx.r4.u32);
}

// PostEffects::InitBoot: the device (0: held here).
void game::PostEffectsInitBoot(Guest& g, uint32_t device) { InitBoot(g, device); }

extern "C" GUEST_FUNC(sub_82137710) {
  SBX_POST_EFFECTS_FALLBACK(sub_82137710)
  game::PostEffectsInitBoot(g, ctx.r3.u32);
}

// ColorFilter's settings getters (slots 11 to 13): f1.
#define SBX_COLOR_FILTER_GET(name, index)                                    \
  extern "C" GUEST_FUNC(name) {                                              \
    SBX_POST_EFFECTS_FALLBACK(name)                                          \
    ctx.f1.f64 = double(float(At<ColorFilter>(ctx.r3.u32)->settings[index])); \
  }

SBX_COLOR_FILTER_GET(sub_82133C68, 0)
SBX_COLOR_FILTER_GET(sub_82133C70, 1)
SBX_COLOR_FILTER_GET(sub_82133C78, 2)

#undef SBX_COLOR_FILTER_GET

// Glow's settings: setters (slots 2 to 12, f1 stored as a float) and getters
// (slots 13 to 23).
#define SBX_GLOW_SET(name, index)                                       \
  extern "C" GUEST_FUNC(name) {                                         \
    SBX_POST_EFFECTS_FALLBACK(name)                                     \
    At<Glow>(ctx.r3.u32)->settings[index] = float(ctx.f1.f64);          \
  }
#define SBX_GLOW_GET(name, index)                                          \
  extern "C" GUEST_FUNC(name) {                                            \
    SBX_POST_EFFECTS_FALLBACK(name)                                        \
    ctx.f1.f64 = double(float(At<Glow>(ctx.r3.u32)->settings[index]));     \
  }

SBX_GLOW_SET(sub_821359D0, 0)
SBX_GLOW_SET(sub_821359D8, 1)
SBX_GLOW_SET(sub_821359E0, 2)
SBX_GLOW_SET(sub_821359E8, 3)
SBX_GLOW_SET(sub_821359F0, 4)
SBX_GLOW_SET(sub_821359F8, 5)
SBX_GLOW_SET(sub_82135A00, 6)
SBX_GLOW_SET(sub_82135A08, 7)
SBX_GLOW_SET(sub_82135A10, 8)
SBX_GLOW_SET(sub_82135A18, 9)
SBX_GLOW_SET(sub_82135A20, 10)
SBX_GLOW_GET(sub_82135A28, 0)
SBX_GLOW_GET(sub_82135A30, 1)
SBX_GLOW_GET(sub_82135A38, 2)
SBX_GLOW_GET(sub_82135A40, 3)
SBX_GLOW_GET(sub_82135A48, 4)
SBX_GLOW_GET(sub_82135A50, 5)
SBX_GLOW_GET(sub_82135A58, 6)
SBX_GLOW_GET(sub_82135A60, 7)
SBX_GLOW_GET(sub_82135A68, 8)
SBX_GLOW_GET(sub_82135A70, 9)
SBX_GLOW_GET(sub_82135A78, 10)

#undef SBX_GLOW_SET
#undef SBX_GLOW_GET

// --- Recording helpers: r4 the command list ---

extern "C" GUEST_FUNC(sub_82131F00) {  // PostEffect::RecordBeginStates
  SBX_POST_EFFECTS_FALLBACK(sub_82131F00)
  ctx.r3.u64 = AddressOf(RecordBeginStates(g, At<CommandList>(ctx.r4.u32)));
}

extern "C" GUEST_FUNC(sub_821321C8) {  // PostEffect::RecordEndStates
  SBX_POST_EFFECTS_FALLBACK(sub_821321C8)
  ctx.r3.u64 = AddressOf(RecordEndStates(g, At<CommandList>(ctx.r4.u32)));
}

// r5 the surface, r6 the depth surface.
extern "C" GUEST_FUNC(sub_82132350) {  // PostEffect::RecordTargets
  SBX_POST_EFFECTS_FALLBACK(sub_82132350)
  ctx.r3.u64 = AddressOf(RecordTargets(g, At<CommandList>(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32));
}

// r5 the 16 bytes, r6 the first constant, r7 the count.
extern "C" GUEST_FUNC(sub_821327D8) {  // PostEffect::RecordPixelConstants
  SBX_POST_EFFECTS_FALLBACK(sub_821327D8)
  ctx.r3.u64 = AddressOf(RecordPixelConstants(g, At<CommandList>(ctx.r4.u32),
                                              At<uint8_t>(ctx.r5.u32), ctx.r6.u32, ctx.r7.u32));
}

// r5 the value, r6 the constant.
extern "C" GUEST_FUNC(sub_82132848) {  // PostEffect::RecordPixelBool
  SBX_POST_EFFECTS_FALLBACK(sub_82132848)
  ctx.r3.u64 = RecordPixelBool(g, At<CommandList>(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32);
}

// f1 the width, f2 the height.
extern "C" GUEST_FUNC(sub_821328B0) {  // PostEffect::RecordTexelSize
  SBX_POST_EFFECTS_FALLBACK(sub_821328B0)
  ctx.r3.u64 = AddressOf(RecordTexelSize(g, At<CommandList>(ctx.r4.u32), ctx.f1.f64, ctx.f2.f64));
}

// r3 the effect, r4 the width, r5 the height, r7 from the origin, f1 the
// shade; r3 the first vertex.
extern "C" GUEST_FUNC(sub_82132908) {  // PostEffect::AddQuad
  SBX_POST_EFFECTS_FALLBACK(sub_82132908)
  ctx.r3.u64 = AddressOf(AddQuad(g, At<PostEffect>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                 ctx.r7.u32 != 0, ctx.f1.f64));
}

// r3 the effect, r5 the texture, r6 the flags, r7 the target index, r8 the
// rectangle only.
extern "C" GUEST_FUNC(sub_82132A30) {  // PostEffect::RecordResolve
  SBX_POST_EFFECTS_FALLBACK(sub_82132A30)
  ctx.r3.u64 = AddressOf(RecordResolve(g, At<PostEffect>(ctx.r3.u32), At<CommandList>(ctx.r4.u32),
                                       ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32 != 0));
}

// --- The Record functions ---

// TextureEffect::Record, ColorFilter::Record, TargetFilter::Record and
// BlurEffect::Record: r3 the effect.
extern "C" GUEST_FUNC(sub_82134188) {
  SBX_POST_EFFECTS_FALLBACK(sub_82134188)
  RecordTextureEffect(g, At<PostEffect>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82133CC8) {
  SBX_POST_EFFECTS_FALLBACK(sub_82133CC8)
  RecordColorFilter(g, At<ColorFilter>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82134628) {
  SBX_POST_EFFECTS_FALLBACK(sub_82134628)
  RecordTargetFilter(g, At<PostEffect>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821331B0) {
  SBX_POST_EFFECTS_FALLBACK(sub_821331B0)
  RecordBlurEffect(g, At<BlurEffect>(ctx.r3.u32));
}

void game::MotionBlurRecord(Guest& g, uint32_t blur) { RecordMotionBlur(g, At<MotionBlur>(blur)); }

void game::GlowRecord(Guest& g, uint32_t glow) { RecordGlow(g, At<Glow>(glow)); }

// Glow::RecordStars: r3 the glow.
extern "C" GUEST_FUNC(sub_82135A80) {
  SBX_POST_EFFECTS_FALLBACK(sub_82135A80)
  GlowRecordStars(g, At<Glow>(ctx.r3.u32));
}

// Glow::RecordStarPass: r3 the glow, r4 the source texture, r5 the taps, r8
// their colors, r9 the pass, f1 the falloff base, f2 its exponent step, f3
// and f4 the offset steps; the target texture is the caller's stack word +92.
extern "C" GUEST_FUNC(sub_82132B38) {
  SBX_POST_EFFECTS_FALLBACK(sub_82132B38)
  const uint32_t target = *At<u32_be>(ctx.r1.u32 + 92);
  GlowRecordStarPass(g, At<Glow>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, At<Vector>(ctx.r8.u32), ctx.r9.u32,
                     ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64, target);
}
