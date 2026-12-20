// The race's screen object, the full-screen speed effect:
// a fan of triangles from the screen's center and
// 20 rings around it, drawn over the frame resolved into the object's texture
// with their texture coordinates pushed out. Its UvMap and UvColumn trees are
// in uv_maps.cpp.

#include "base/float_convert.h"
#include "game/command_list.h"
#include "game/model.h"
#include "game/render_services.h"
#include "game/c_runtime.h"
#include "game/screen_objects.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/race_camera.h"
#include "game/video_output.h"
#include "renderer/device_resources.h"
#include "renderer/resource_hooks.h"

#include <bit>
#include <cmath>


namespace {

using game::Command;
using game::CommandChunkHeader;
using game::FanOffset;
using game::ScreenObject;
using game::ScreenVertex;
using game::UvColumn;
using game::UvColumnNode;
using game::UvMap;
using game::UvMapEntry;
using game::UvMapNode;
using game::UvPoint;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;


void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

float ToFloat(uint32_t value) { return float(double(value)); }

constexpr float kOneOver180 = 0.0055555556900799274f;
constexpr float kRadiansPerDegree = 0.01745329238474369f;
constexpr float kRingWidth = 0.035f;  // A ring's radius step (the screen is 1 across).
constexpr float kTicksPerSecond = 30.0f;

// The source's virtuals: three values it's read for when the object starts,
// and set again with the strength. Its class isn't known.
struct ScreenSourceSlots {
  static constexpr uint32_t kSetFirst = 2;
  static constexpr uint32_t kSetSecond = 10;
  static constexpr uint32_t kSetThird = 11;
  static constexpr uint32_t kFirst = 13;
  static constexpr uint32_t kSecond = 21;
  static constexpr uint32_t kThird = 22;
};

// The C runtime's math (f1 in, f1 out).
double Cos(Guest& g, double value) {
  g.ctx.f1.f64 = value;
  return g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);
}
double Sin(Guest& g, double value) {
  g.ctx.f1.f64 = value;
  return g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);
}
double Floor(Guest& g, double value) {
  g.ctx.f1.f64 = value;
  return g.ctx.f1.f64 = game::crt::Floor(g, value);
}
// Library math (r4 27 into sub_8258F5A0; only the curve matters here).
double Curve(Guest& g, double value) {
  g.ctx.f1.f64 = value;
  return g.ctx.f1.f64 = game::crt::Log10(g, value);
}

// A ring point's map key: the coordinate rounded to 0.001.
double RingKey(Guest& g, double value) {
  const double key = Floor(g, std::fma(value, 1000.0, 0.5)) * 0.001;
  ScalarFloats(g);
  return key;
}

// D3DVERTEXELEMENT9; Init leaves the pad byte as the stack held it.
struct VertexElement {
  u16_be stream;
  u16_be offset;
  u32_be type;
  uint8_t method;
  uint8_t usage;
  uint8_t usage_index;
  uint8_t unwritten;
};
GUEST_SIZE(VertexElement, 12);

// The video object's slot 7, then that one's slot 3.
void* Device(Guest& g) {
  void* owner = At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kDisplay)), game::DisplaySlots::kVideoOutput));
  return At<void>(g.CallVirtual(owner, game::VideoOutputSlots::kSettings));
}

void ReleaseResource(Guest& g, u32_be& resource) {
  renderer::device::Release(g,
                            At<renderer::device::ResourceHeader>(resource));  // Resource::Release
  resource = 0;
}

void Release(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 128);
  u32_be* lock = At<u32_be>(frame.Local(80));
  *lock = game::VideoOutputLockDevice(g, reinterpret_cast<game::DisplaySettings*>(Device(g)));  // Device::Lock
  ReleaseResource(g, object->vertex_declaration);
  ReleaseResource(g, object->texture);
  game::VideoOutputUnlockDevice(g, reinterpret_cast<game::DisplaySettings*>(Device(g)), lock);  // Device::Unlock
}

// --- Set-up ---

// ScreenObject::BuildFan: a triangle every half degree from the center to the
// screen's edges (one side a quarter turn, from 45 degrees), the edge points'
// texture coordinates pushed out by noise drawn every second point.
void BuildFan(Guest& g, ScreenObject* object) {
  ScalarFloats(g);
  const float height = ToFloat(object->height);
  const float width = ToFloat(object->width);
  const ScreenVertex center{width * 0.5f, height * 0.5f, 0x7FFFFFFFu, 0.5f, 0.5f};
  const float x_step = width * kOneOver180;
  const float y_step = height * kOneOver180;
  const uint32_t fan = AddressOf(object->fan);
  float along = 0.0f;  // Steps along the side.
  ScreenVertex point{};
  float u_offset = 0.0f;
  float v_offset = 0.0f;
  for (float angle = 45.0f; angle < 405.0f; angle = angle + 0.5f) {
    *Element<ScreenVertex>(fan, object->fan_count) = center;
    object->fan_count += 1;
    const int32_t step = int32_t((angle - 45.0f) * -4.0f);
    for (int32_t first = 1; first >= 0; first--) {
      const float back = float(double(first));
      if (!(angle < 45.0f) && angle < 135.0f) {  // The bottom edge, right to left.
        if (angle == 45.0f) {
          along = 180.0f;
        }
        v_offset = 0.5f;
        point.y = height;
        const float d = along - back;
        point.x = d * x_step;
        u_offset = d * kOneOver180 - 0.5f;
        if (first == 0) {
          along = along - 1.0f;
        }
      } else if (!(angle < 135.0f) && angle < 225.0f) {  // The left edge, bottom to top.
        if (angle == 135.0f) {
          along = 180.0f;
        }
        point.x = 0.0f;
        u_offset = -0.5f;
        const float d = along - back;
        point.y = d * y_step;
        v_offset = d * kOneOver180 - 0.5f;
        if (first == 0) {
          along = along - 1.0f;
        }
      } else if (!(angle < 225.0f) && angle < 315.0f) {  // The top edge, left to right.
        if (angle == 225.0f) {
          along = 0.0f;
        }
        point.y = 0.0f;
        v_offset = -0.5f;
        const float d = back + along;
        point.x = d * x_step;
        u_offset = d * kOneOver180 - 0.5f;
        if (first == 0) {
          along = along + 1.0f;
        }
      } else if (!(angle < 315.0f) && angle < 405.0f) {  // The right edge, top to bottom.
        if (angle == 315.0f) {
          along = 0.0f;
        }
        u_offset = 0.5f;
        point.x = width;
        const float d = back + along;
        point.y = d * y_step;
        v_offset = d * kOneOver180 - 0.5f;
        if (first == 0) {
          along = along + 1.0f;
        }
      }
      if (object->noise_toggle == 0) {
        const int32_t random = game::crt::Rand(g);  // rand
        ScalarFloats(g);
        // -0.0375 to 0.0125.
        object->fan_noise = float(std::fma(double(float(double(random))), double(1.5259255405908334e-06f),
                                           -double(0.0375f)));
      }
      const double noise = double(float(object->fan_noise));
      point.color = 0x7FFFFFFFu;
      point.u = float(std::fma(noise, double(u_offset), double(u_offset))) + 0.5f;
      point.v = float(std::fma(noise, double(v_offset), double(v_offset))) + 0.5f;
      *Element<ScreenVertex>(fan, object->fan_count) = point;
      object->fan_count += 1;
      FanOffset* offset = Element<FanOffset>(AddressOf(object->fan_offsets),
                                             uint32_t((first == 0 ? 1 : 0) - step));
      offset->v = v_offset;
      offset->u = u_offset;
      object->noise_toggle = object->noise_toggle ^ 1u;
    }
  }
}

// ScreenObject::AddRingPoint: the point's (u, v) kept in the map under its
// rounded x, then y (a new column for a new x; a y already there is kept).
void AddRingPoint(Guest& g, ScreenObject* object, double x, double y, double u, double v) {
  ScalarFloats(g);
  const double key_x = RingKey(g, x);
  const double key_y = RingKey(g, y);
  UvMap* map = &object->uv_map;
  UvMapNode* found = game::UvMapFind(map, key_x);
  UvPoint point;
  point.key = key_y;
  point.u = float(u);
  point.v = float(v);
  if (found == map->head) {
    // A new column with the point. It's copied into a pair, the pair into the
    // map's value, and that into the map's node, as the game's std::map does.
    UvColumn column;
    game::UvColumnConstruct(g, &column);
    game::UvColumnInsertUnique(g, &column, &point);
    UvMapEntry pair;
    pair.key = key_x;
    game::UvColumnConstruct(g, &pair.column);
    game::UvColumnCopy(g, &pair.column, &column);
    UvMapEntry value;
    value.key = pair.key;
    game::UvColumnConstruct(g, &value.column);
    game::UvColumnCopy(g, &value.column, &pair.column);
    game::UvMapInsertUnique(g, map, &value);
    game::UvColumnDestroy(g, &value.column);
    game::UvColumnDestroy(g, &pair.column);
    game::UvColumnDestroy(g, &column);
    return;
  }
  UvColumn* column = &found->value.column;
  if (game::UvColumnFind(column, key_y) != column->head) {
    return;
  }
  game::UvColumnInsertUnique(g, column, &point);
}

// One ring vertex at the angle and radius (the screen 1 across), kept in the map too.
void AddRingVertex(Guest& g, ScreenObject* object, float angle, float radius) {
  const float cosine = float(Cos(g, angle));
  ScalarFloats(g);
  const float u = float(std::fma(double(cosine), double(radius), 0.5));
  const float sine = float(Sin(g, angle));
  ScalarFloats(g);
  const float v = float(std::fma(double(sine), double(radius), 0.5));
  const float x = ToFloat(object->width) * u;
  const float y = ToFloat(object->height) * v;
  *Element<ScreenVertex>(AddressOf(object->rings), object->ring_count) = {x, y, 0xFFFFFFFFu, u, v};
  object->ring_count += 1;
  AddRingPoint(g, object, x, y, u, v);
}

// ScreenObject::BuildRings: 20 rings of 36 points, a strip of inner and outer
// points each.
void BuildRings(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 272);
  ScalarFloats(g);
  for (uint32_t ring = 0; ring < 20; ring++) {
    const float inner = float(double(ring)) * kRingWidth;
    const float outer = float(double(ring + 1)) * kRingWidth;
    for (uint32_t degrees = 0; degrees < 360; degrees += 10) {
      const float angle = float(double(degrees)) * kRadiansPerDegree;
      AddRingVertex(g, object, angle, inner);
      AddRingVertex(g, object, angle, outer);
    }
  }
}

// ScreenObject::Init: the object's settings, the fan and rings, then its
// texture and vertex declaration under the device lock.
void Init(Guest& g, ScreenObject* object, uint32_t width, uint32_t height, uint32_t x, uint32_t y,
          int32_t camera_pass, uint32_t sort_key) {
  guest::StackFrame frame(g.ctx, 176);
  object->sort_key = sort_key;
  object->y = y;
  object->camera_pass = camera_pass;
  object->fan_count = 0;
  object->x = x;
  object->running = 0;
  object->fan_noise = 0.0f;
  object->hidden = 0;
  object->stopping = 0;
  object->noise_toggle = 0;
  object->source = 0;
  object->rings_settled = 0;
  object->fade_out_seconds = 1.0f;
  object->ring_count = 0;
  object->source_target_40 = 0.25f;
  object->width = width;
  object->source_target_44 = kRingWidth;
  object->height = height;
  object->fade_ticks = 0;
  object->source_target_48 = 0.6f;
  object->wave_ticks = 0.0f;
  object->wave_offset = 0;
  object->wave_seconds = 0.5f;
  object->wave_level = 0.0f;
  object->strength_set = 1;
  object->fade_in_seconds = 1.0f;
  object->wave_rising = 0;
  BuildFan(g, object);
  BuildRings(g, object);

  u32_be* lock = At<u32_be>(frame.Local(80));
  *lock = game::VideoOutputLockDevice(g, reinterpret_cast<game::DisplaySettings*>(Device(g)));  // Device::Lock
  // Device::CreateTexture(width, height, depth, levels, usage, A8R8G8B8, 0, type).
  object->texture = renderer::device::CreateTextureOfType(
      g, uint32_t(object->width), uint32_t(object->height), 1u, 1u, 1u, 0x18280186u, 0u, 3u);
  // Position (FLOAT2), color (D3DCOLOR), texture coordinate (FLOAT2), the end.
  VertexElement* elements = At<VertexElement>(frame.Local(96));
  const struct {
    uint16_t stream, offset;
    uint32_t type;
    uint8_t usage;
  } kElements[4] = {{0, 0, 0x002C23A5u, 0}, {0, 8, 0x00182886u, 10}, {0, 12, 0x002C23A5u, 5},
                    {255, 0, 0xFFFFFFFFu, 0}};
  for (int i = 0; i < 4; i++) {
    elements[i].stream = kElements[i].stream;
    elements[i].offset = kElements[i].offset;
    elements[i].type = kElements[i].type;
    elements[i].method = 0;
    elements[i].usage = kElements[i].usage;
    elements[i].usage_index = 0;
  }
  object->vertex_declaration =
      renderer::device::CreateVertexDeclaration(g, AddressOf(elements));  // CreateVertexDeclaration
  game::VideoOutputUnlockDevice(g, reinterpret_cast<game::DisplaySettings*>(Device(g)), lock);  // Device::Unlock
}

// --- Strength and the source ---

// ScreenObject::SetSourceValues: the source's three values moved from the kept
// ones toward the targets by the strength (the first by the strength's curve).
void SetSourceValues(Guest& g, ScreenObject* object, double strength) {
  if (object->source == 0) {
    return;
  }
  ScalarFloats(g);
  double first, second, third;
  if (!(strength < double(0.1f))) {
    const double curve = double(float(Curve(g, strength)));
    ScalarFloats(g);
    const double kept_32 = double(float(object->source_value_32));
    const double kept_36 = double(float(object->source_value_36));
    const double target_40 = double(float(object->source_target_40));
    const float span_32 = float(object->source_value_32) - float(object->source_target_44);
    const float span_28 = float(object->source_value_28) - float(object->source_target_40);
    const float span_36 = float(object->source_value_36) - float(object->source_target_48);
    second = double(float(-std::fma(double(span_32), strength, -kept_32)));
    first = double(float(-std::fma(double(span_28), curve, -target_40)));
    third = double(float(-std::fma(double(span_36), strength, -kept_36)));
  } else {
    first = double(float(object->source_value_28));
    second = double(float(object->source_value_32));
    third = double(float(object->source_value_36));
  }
  g.ctx.f1.f64 = first;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetFirst);
  g.ctx.f1.f64 = second;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetSecond);
  g.ctx.f1.f64 = third;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetThird);
}

// The same by the ring wave's level, above 0.2 (full from 0.6).
void SetSourceValuesForWave(Guest& g, ScreenObject* object) {
  if (object->source == 0) {
    return;
  }
  ScalarFloats(g);
  const float level = object->wave_level;
  if (!(level > 0.2f)) {
    return;
  }
  const float amount = !(level > 0.6f) ? (level - 0.2f) * 2.499999761581421f : 1.0f;
  const double curve = double(float(Curve(g, amount)));
  ScalarFloats(g);
  const double kept_32 = double(float(object->source_value_32));
  const double kept_36 = double(float(object->source_value_36));
  const double target_40 = double(float(object->source_target_40));
  const float span_32 = float(object->source_value_32) - float(object->source_target_44);
  const float span_36 = float(object->source_value_36) - float(object->source_target_48);
  const float span_28 = float(object->source_value_28) - float(object->source_target_40);
  const double second = double(float(-std::fma(double(span_32), double(amount), -kept_32)));
  const double third = double(float(-std::fma(double(span_36), double(amount), -kept_36)));
  const double first = double(float(-std::fma(double(span_28), curve, -target_40)));
  g.ctx.f1.f64 = first;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetFirst);
  g.ctx.f1.f64 = second;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetSecond);
  g.ctx.f1.f64 = third;
  g.CallVirtual(At<void>(object->source), ScreenSourceSlots::kSetThird);
}

// --- The draw's steps ---

// ScreenObject::ShakeFan: new noise for each triangle's two edge points, by
// the strength.
void ShakeFan(Guest& g, ScreenObject* object, double strength) {
  ScalarFloats(g);
  for (uint32_t step = 0; step < 720; step++) {
    const int32_t random = game::crt::Rand(g);  // rand
    ScalarFloats(g);
    float noise = float(std::fma(double(float(double(random))), double(3.051851081181667e-06f),
                                 -double(0.075f)));
    noise = float(double(noise) * strength);
    for (uint32_t i = 0; i < 2; i++) {
      const FanOffset& offset = object->fan_offsets[2 * step + i];
      const double u = double(float(offset.u));
      const double v = double(float(offset.v));
      ScreenVertex& vertex = object->fan[3 * step + 1 + i];
      vertex.u = float(std::fma(u, double(noise), u)) + 0.5f;
      vertex.v = float(std::fma(v, double(noise), v)) + 0.5f;
    }
  }
}

// A ring point's node in the map, or nullptr.
UvColumnNode* FindRingPoint(Guest& g, ScreenObject* object, double x, double y) {
  ScalarFloats(g);
  const double key_x = RingKey(g, x);
  const double key_y = RingKey(g, y);
  UvMap* map = &object->uv_map;
  UvMapNode* found = game::UvMapFind(map, key_x);
  if (found == map->head) {
    return nullptr;
  }
  UvColumn* column = &found->value.column;
  UvColumnNode* point = game::UvColumnFind(column, key_y);
  return point == column->head ? nullptr : point;
}

// ScreenObject::SetRingUv: a ring point's (u, v) in the map, if it's there.
void SetRingUv(Guest& g, ScreenObject* object, double x, double y, double u, double v) {
  UvColumnNode* point = FindRingPoint(g, object, x, y);
  if (point == nullptr) {
    return;
  }
  point->value.u = float(u);
  point->value.v = float(v);
}

// ScreenObject::FindRingUv: a ring point's (u, v) from the map; false if missing.
bool FindRingUv(Guest& g, ScreenObject* object, double x, double y, f32_be* u, f32_be* v) {
  const UvColumnNode* point = FindRingPoint(g, object, x, y);
  if (point == nullptr) {
    return false;
  }
  *u = base::QuietNaN(point->value.u);
  *v = base::QuietNaN(point->value.v);
  return true;
}

// ScreenObject::UpdateRings: a wave out through the rings (their texture
// coordinates turned and pushed out, ring by ring), then every ring vertex's
// (u, v) taken from the map. False once the wave is back at 0.
bool UpdateRings(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 336);
  ScalarFloats(g);
  const float length = object->wave_seconds * kTicksPerSecond;
  const float ticks = object->wave_ticks + 1.0f;
  object->wave_ticks = ticks;
  if (ticks > length) {
    object->wave_ticks = 0.0f;
  }
  object->wave_offset = object->wave_offset + (object->wave_rising != 0 ? 2 : -2);
  if (object->wave_offset > 5) {
    object->wave_offset = 5;
    object->wave_rising = 0;
  } else if (object->wave_offset < -5) {
    object->wave_offset = -5;
    object->wave_rising = 1;
  }
  int32_t offset = object->wave_offset;
  bool rising = object->wave_rising != 0;

  const float half = length * 0.5f;
  for (uint32_t ring = 0; ring < 20; ring++) {
    const float scale = float(double(ring + 1));
    const float radius = scale * kRingWidth;
    for (uint32_t degrees = 0; degrees < 360; degrees += 10) {
      const float angle = float(double(degrees)) * kRadiansPerDegree;
      const double cosine = Cos(g, angle);
      ScalarFloats(g);
      const float x = float(std::fma(double(float(cosine)), double(radius), 0.5)) * ToFloat(object->width);
      const double sine = Sin(g, angle);
      ScalarFloats(g);
      const float now = object->wave_ticks;
      const float y = float(std::fma(double(float(sine)), double(radius), 0.5)) * ToFloat(object->height);
      // The wave's front passes out in the first half, its back in the second.
      bool in_wave;
      if (now < half) {
        in_wave = !(float(double(ring)) > now / half * 20.0f);
      } else {
        in_wave = !(float(double(ring)) < (now - half) / half * 20.0f);
      }
      float push = 0.0f;
      int32_t turned = int32_t(degrees);
      if (in_wave) {
        push = float(double(offset / 5)) * 0.0010000000474974513f;
        turned = int32_t(degrees + uint32_t(offset));
      }
      const float turned_angle = float(double(turned)) * kRadiansPerDegree;
      const float turned_cosine = float(Cos(g, turned_angle));
      ScalarFloats(g);
      const double turned_sine = Sin(g, turned_angle);
      ScalarFloats(g);
      const float reach = (push + kRingWidth) * scale;
      const float v = float(std::fma(double(reach), double(float(turned_sine)), 0.5));
      const float u = float(std::fma(double(reach), double(turned_cosine), 0.5));
      SetRingUv(g, object, x, y, u, v);
    }
    offset += rising ? 2 : -2;
    if (offset > 5) {
      offset = 5;
      rising = false;
    } else if (offset < -5) {
      offset = -5;
      rising = true;
    }
  }

  f32_be* u = At<f32_be>(frame.Local(80));
  f32_be* v = At<f32_be>(frame.Local(88));
  for (uint32_t i = 0; i < object->ring_count; i++) {
    ScreenVertex* vertex = Element<ScreenVertex>(AddressOf(object->rings), i);
    if (FindRingUv(g, object, double(float(vertex->x)), double(float(vertex->y)), u, v)) {
      vertex->u = float(*u);
      vertex->v = float(*v);
    }
  }
  ScalarFloats(g);
  const float now = object->wave_ticks;
  object->wave_level = now / length;
  return now != 0.0f;
}

// --- Record ---

uint32_t RenderScene(Guest& g) {
  return g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene);
}
uint32_t Commands(Guest& g) {
  return g.CallVirtual(At<void>(RenderScene(g)), game::RenderSceneSlots::kCommandList);
}
// The next slot of the scene's command list (fetched again for each, as the game).
uint32_t NextSlot(Guest& g) {
  return game::CommandListTake(g, At<game::CommandList>(Commands(g)), 1u);  // CommandList::AllocateSlots
}
void Header(Guest& g, uint32_t command, uint32_t count, uint32_t argument) {
  Command* slot = At<Command>(NextSlot(g));
  slot->command = command;
  slot->count = count;
  slot->argument = argument;
}
// A payload slot of two words (the third left alone).
void Pair(Guest& g, uint32_t first, uint32_t second) {
  game::CommandSlot* slot = At<game::CommandSlot>(NextSlot(g));
  slot->words[0] = first;
  slot->words[1] = second;
}
void Triple(Guest& g, uint32_t first, uint32_t second, uint32_t third) {
  game::CommandSlot* slot = At<game::CommandSlot>(NextSlot(g));
  slot->words[0] = first;
  slot->words[1] = second;
  slot->words[2] = third;
}

constexpr uint32_t kTriangleList = 4;
constexpr uint32_t kTriangleStrip = 6;

void Draw(Guest& g, uint32_t primitive, uint32_t vertices, uint32_t count) {
  Header(g, 19, 1, 0);
  game::InlineDrawItem* draw = At<game::InlineDrawItem>(NextSlot(g));
  draw->type = primitive;
  draw->stride = 20;
  draw->vertices = vertices;
  draw->count = uint16_t(count);
}

// The render states the draw sets and puts back: {state, value} pairs.
void RenderStates(Guest& g, uint32_t first, uint32_t second, uint32_t third, uint32_t fourth) {
  Header(g, 1, 4, 0);
  Pair(g, 60, first);
  Pair(g, 40, second);
  Pair(g, 308, third);
  Pair(g, 56, fourth);
}

// The fan's strength: fading in over fade_in_seconds, out over fade_out_seconds.
// `full` once faded in.
float FadedStrength(ScreenObject* object, bool* full) {
  const float fade_in = object->fade_in_seconds * kTicksPerSecond;
  const float ticks = ToFloat(object->fade_ticks);
  *full = false;
  if (ticks < fade_in && object->stopping == 0) {
    return (ticks / fade_in + 1.0f) * object->strength * 0.5f;
  }
  if (object->stopping == 0) {
    *full = true;
    return object->strength;
  }
  const float strength = object->strength;
  return ticks / (object->fade_out_seconds * kTicksPerSecond) * strength;
}

// ScreenObject::Record: while running, a chunk that resolves the object's
// screen rectangle into its texture and draws the rings (while the wave runs)
// and the fan over it; once faded out, the object stops.
void Record(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 288);
  if (object->running == 0) {
    object->strength_set = 0;
    return;
  }
  game::CommandListOpenChunk(g, At<game::CommandList>(Commands(g)));  // CommandList::OpenChunk
  CommandChunkHeader* chunk = At<CommandChunkHeader>(NextSlot(g));
  chunk->link = 0;
  chunk->kind = 5;
  const game::CameraPass* pass = Element<game::CameraPass>(game::kCameraPasses, uint32_t(object->camera_pass));

  Header(g, 30, 1, 0);  // The viewport.
  game::ViewportCommandItem* viewport = At<game::ViewportCommandItem>(NextSlot(g));
  viewport->x = uint16_t(int32_t(pass->viewport_x));
  viewport->y = uint16_t(int32_t(pass->viewport_y));
  viewport->width = uint16_t(int32_t(pass->viewport_width));
  viewport->min_depth = 0.0f;
  viewport->max_depth = 1.0f;
  viewport->height = uint16_t(int32_t(pass->viewport_height));

  Header(g, 25, 1, 0);  // The resolve into the texture.
  game::ResolveItem* resolve = At<game::ResolveItem>(game::CommandListTakeResolve(g, At<game::CommandList>(Commands(g)), 0u));
  resolve->flags = (object->x != 0 || object->y != 0) ? 3u : 2u;
  resolve->resolve_flags = 0;
  resolve->clear_z = 0.0f;
  resolve->level = 0;
  resolve->slice = 0;
  resolve->unknown_52 = 0;
  resolve->texture = object->texture;
  resolve->clear_color[3] = 255;
  resolve->clear_color[0] = 0;
  resolve->clear_color[1] = 0;
  resolve->clear_color[2] = 0;
  resolve->color_format = 0x18280186u;
  resolve->target_index = 0;
  resolve->depth_format = 0x1A220197u;
  resolve->source_rect.left = object->x;
  resolve->source_rect.top = object->y;
  resolve->source_rect.right = object->width + object->x;
  resolve->source_rect.bottom = object->height + object->y;

  RenderStates(g, 1, 0, 0, 0);
  Header(g, 3, 1, 0);
  Pair(g, 0, 0x10706);
  pass = Element<game::CameraPass>(game::kCameraPasses, uint32_t(object->camera_pass));
  const float viewport_y = float(double(int32_t(pass->viewport_y)));
  const float viewport_x = float(double(int32_t(pass->viewport_x)));
  Header(g, 7, 1, 0x10001);  // The viewport's corner, as shader constants.
  f32_be* corner = At<f32_be>(NextSlot(g));
  corner[0] = viewport_x;
  corner[1] = viewport_y;
  corner[2] = 0.0f;
  corner[3] = 0.0f;
  Header(g, 8, 1, 0);  // The shaders.
  u32_be* shader = At<u32_be>(NextSlot(g));
  *shader = game::SharedVertexShader(8u);
  Header(g, 9, 1, 0);
  shader = At<u32_be>(NextSlot(g));
  *shader = game::SharedPixelShader(8u);
  Header(g, 10, 1, 0);
  *At<u32_be>(NextSlot(g)) = object->vertex_declaration;
  Header(g, 4, 1, 0);  // The texture.
  Pair(g, 0, object->texture);
  Header(g, 2, 5, 0);  // Its sampler states.
  Triple(g, 0, 0, 2);
  Triple(g, 0, 4, 2);
  Triple(g, 0, 20, 1);
  Triple(g, 0, 16, 1);
  Triple(g, 0, 24, 2);

  if (object->rings_settled == 0) {
    if (object->strength_set != 0 && object->hidden == 0) {
      object->rings_settled = UpdateRings(g, object) ? 0 : 1;
    }
    if (object->ring_count != 0) {
      Draw(g, kTriangleStrip, AddressOf(object->rings), object->ring_count);
    }
  }
  SetSourceValuesForWave(g, object);
  ScalarFloats(g);
  if (object->wave_level > 0.6f || object->rings_settled != 0) {
    bool full;
    const float strength = FadedStrength(object, &full);
    if (object->strength_set != 0 && object->hidden == 0) {
      ShakeFan(g, object, strength);
      if (!full && object->stopping == 0) {
        object->fade_ticks += 1;
      } else if (!full && object->stopping != 0 && object->fade_ticks != 0) {
        object->fade_ticks -= 1;
      }
    }
    if (object->fan_count != 0) {
      Draw(g, kTriangleList, AddressOf(object->fan), object->fan_count);
    }
    if (object->stopping != 0) {
      SetSourceValues(g, object, strength);
    }
    if (object->fade_ticks == 0) {
      object->wave_level = 0.0f;
      object->running = 0;
      object->rings_settled = 0;
      object->fade_ticks = 0;
      object->stopping = 0;
      object->wave_ticks = 0.0f;
    }
  }

  RenderStates(g, 1, 1, 1, 6);
  Header(g, 36, 0, 0);
  game::CommandListCloseChunk(At<game::CommandList>(Commands(g)));  // CommandList::CloseChunk
  void* queue = At<void>(g.CallVirtual(At<void>(RenderScene(g)), game::RenderSceneSlots::kRenderQueue));
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(queue, game::RenderQueueSlots::kSubmit, chunk, object->sort_key);
  object->strength_set = 0;
}

}  // namespace

// ScreenObject::~ScreenObject
void game::ScreenObjectDestroy(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 96);
  Release(g, object);
  game::UvMapDestroy(g, &object->uv_map);
}

// ScreenObject::Start
void game::ScreenObjectStart(Guest& g, ScreenObject* object) {
  const game::CameraPass* pass = guest::Element<game::CameraPass>(game::kCameraPasses,
                                                                  object->camera_pass);
  if (pass == nullptr || pass->enabled == 0 || object->running != 0) {
    return;
  }
  object->running = 1;
  if (object->source == 0) {
    return;
  }
  void* source = At<void>(object->source);
  g.CallVirtual(source, ScreenSourceSlots::kFirst);
  object->source_value_28 = float(g.ctx.f1.f64);
  source = At<void>(object->source);
  g.CallVirtual(source, ScreenSourceSlots::kSecond);
  object->source_value_32 = float(g.ctx.f1.f64);
  source = At<void>(object->source);
  g.CallVirtual(source, ScreenSourceSlots::kThird);
  object->source_value_36 = float(g.ctx.f1.f64);
}

// ScreenObject::Stop
void game::ScreenObjectStop(ScreenObject* object) {
  if (object->stopping == 0 && object->running != 0) {
    object->stopping = 1;
  }
}

// ScreenObject::SetSpeed: a NaN strength passes the clamp.
void game::ScreenObjectSetSpeed(Guest& g, ScreenObject* object, double strength) {
  if (object->running != 0) {
    g.ctx.f1.f64 = 0.0;
    SetSourceValues(g, object, 0.0);
  }
  object->strength_set = 1;
  if (strength > 1.0) {
    strength = 1.0;
  } else if (strength < 0.0) {
    strength = 0.0;
  }
  object->strength = float(strength);
}

// ScreenObject::ScreenObject
ScreenObject* game::ScreenObjectConstruct(Guest& g, ScreenObject* object, uint32_t width,
                                          uint32_t height, uint32_t x, uint32_t y,
                                          int32_t camera_pass, uint32_t sort_key) {
  guest::StackFrame frame(g.ctx, 144);
  game::UvMapConstruct(g, &object->uv_map);
  Init(g, object, width, height, x, y, camera_pass, sort_key);
  return object;
}

void game::ScreenObjectRecord(Guest& g, ScreenObject* object) { ::Record(g, object); }

#define SBX_SCREEN_OBJECTS_FALLBACK(address) \
  GUEST_FUNC_PROLOGUE();                     \
  Guest g(ctx, base);

// ScreenObject::Start and Stop: r3 the object.
extern "C" GUEST_FUNC(sub_8212DB48) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212DB48)
  game::ScreenObjectStart(g, At<ScreenObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8212DBF8) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212DBF8)
  game::ScreenObjectStop(At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::SetSpeed: r3 the object, f1 the strength.
extern "C" GUEST_FUNC(sub_8212E928) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212E928)
  game::ScreenObjectSetSpeed(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64);
}

// ScreenObject::Release: r3 the object.
extern "C" GUEST_FUNC(sub_8212DDE0) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212DDE0)
  Release(g, At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::~ScreenObject: r3 the object.
extern "C" GUEST_FUNC(sub_82131B98) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_82131B98)
  game::ScreenObjectDestroy(g, At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::ScreenObject: r3 the object, r4 width, r5 height, r6 x, r7 y,
// r8 the camera pass, r9 the sort key. Returns r3.
extern "C" GUEST_FUNC(sub_82131BD0) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_82131BD0)
  ScreenObject* object = game::ScreenObjectConstruct(g, At<ScreenObject>(ctx.r3.u32), ctx.r4.u32,
                                                     ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.s32,
                                                     ctx.r9.u32);
  ctx.r3.u64 = AddressOf(object);
}

// ScreenObject::Init: as the constructor.
extern "C" GUEST_FUNC(sub_821318D0) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_821318D0)
  Init(g, At<ScreenObject>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.s32,
       ctx.r9.u32);
}

// ScreenObject::BuildFan and BuildRings: r3 the object.
extern "C" GUEST_FUNC(sub_8212DE70) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212DE70)
  BuildFan(g, At<ScreenObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821315A8) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_821315A8)
  BuildRings(g, At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::AddRingPoint and SetRingUv: r3 the object, f1 x, f2 y, f3 u, f4 v.
extern "C" GUEST_FUNC(sub_82131368) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_82131368)
  AddRingPoint(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64);
}

extern "C" GUEST_FUNC(sub_8212EF90) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212EF90)
  SetRingUv(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64);
}

// ScreenObject::FindRingUv: r3 the object, f1 x, f2 y, r6 and r7 where u and v
// go. Returns r3 1 if found.
extern "C" GUEST_FUNC(sub_8212F0F0) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212F0F0)
  const bool found = FindRingUv(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64,
                                At<f32_be>(ctx.r6.u32), At<f32_be>(ctx.r7.u32));
  ctx.r3.u64 = found ? 1 : 0;
}

// ScreenObject::UpdateRings: r3 the object. Returns r3 0 once the wave is done.
extern "C" GUEST_FUNC(sub_8212F278) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212F278)
  ctx.r3.u64 = UpdateRings(g, At<ScreenObject>(ctx.r3.u32)) ? 1 : 0;
}

// ScreenObject::ShakeFan and SetSourceValues: r3 the object, f1 the strength.
extern "C" GUEST_FUNC(sub_8212E258) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212E258)
  ShakeFan(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_8212E440) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212E440)
  SetSourceValues(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64);
}

// ScreenObject::SetSourceValuesForWave: r3 the object.
extern "C" GUEST_FUNC(sub_8212E320) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212E320)
  SetSourceValuesForWave(g, At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::ToggleHidden: r3 the object.
void game::ScreenObjectToggleHidden(ScreenObject* object) { object->hidden = object->hidden == 0 ? 1 : 0; }
extern "C" GUEST_FUNC(sub_8212DB30) {
  SBX_SCREEN_OBJECTS_FALLBACK(sub_8212DB30)
  game::ScreenObjectToggleHidden(At<ScreenObject>(ctx.r3.u32));
}
