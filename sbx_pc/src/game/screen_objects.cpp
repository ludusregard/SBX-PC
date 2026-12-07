// The race's screen object, the full-screen speed effect
// (--native_screen_objects). The UvMap and UvColumn trees (std::map on the
// game's heap), the rings' set-up and the draw are still recompiled.

#include "game/screen_objects.h"

#include "base/settings.h"
#include "game/race_camera.h"

SBX_SETTING_BOOL(native_screen_objects, true, "Overrides", "Menus and UI", "Race screen object.");

namespace {

using game::ScreenObject;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kVideo = 0x8265CD68;  // Holds the device's owner.

bool On() { return SBX_GET(native_screen_objects); }

// The video object's slot 7, then that one's slot 3.
void* Device(Guest& g) {
  void* owner = At<void>(g.CallVirtual(At<void>(*At<u32_be>(kVideo)), 7));
  return At<void>(g.CallVirtual(owner, 3));
}

void ReleaseResource(Guest& g, u32_be& resource) {
  g.Call(sub_822A3DB8, resource);  // Resource::Release
  resource = 0;
}


void Release(Guest& g, ScreenObject* object) {
  guest::StackFrame frame(g.ctx, 128);
  u32_be* lock = At<u32_be>(frame.Local(80));
  *lock = g.Call(sub_82573468, Device(g));  // Device::Lock
  ReleaseResource(g, object->vertex_declaration);
  ReleaseResource(g, object->texture);
  g.Call(sub_825734A8, Device(g), lock);  // Device::Unlock
}

}  // namespace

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
  g.CallVirtual(source, 13);
  object->source_value_28 = float(g.ctx.f1.f64);
  source = At<void>(object->source);
  g.CallVirtual(source, 21);
  object->source_value_32 = float(g.ctx.f1.f64);
  source = At<void>(object->source);
  g.CallVirtual(source, 22);
  object->source_value_36 = float(g.ctx.f1.f64);
}

// ScreenObject::Stop
void game::ScreenObjectStop(ScreenObject* object) {
  if (object->stopping == 0 && object->running != 0) {
    object->stopping = 1;
  }
}

// ScreenObject::SetSpeed: a NaN strength passes the clamp. sub_8212E440 is
// the speed step.
void game::ScreenObjectSetSpeed(Guest& g, ScreenObject* object, double strength) {
  if (object->running != 0) {
    g.ctx.f1.f64 = 0.0;
    g.Call(sub_8212E440, object);
  }
  object->strength_set = 1;
  if (strength > 1.0) {
    strength = 1.0;
  } else if (strength < 0.0) {
    strength = 0.0;
  }
  object->strength = float(strength);
}

// ScreenObject::Start and Stop: r3 the object.
extern "C" REX_FUNC(sub_8212DB48) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8212DB48(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::ScreenObjectStart(g, At<ScreenObject>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8212DBF8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8212DBF8(ctx, base);
    return;
  }
  game::ScreenObjectStop(At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::SetSpeed: r3 the object, f1 the strength.
extern "C" REX_FUNC(sub_8212E928) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8212E928(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::ScreenObjectSetSpeed(g, At<ScreenObject>(ctx.r3.u32), ctx.f1.f64);
}

// ScreenObject::Release: r3 the object.
extern "C" REX_FUNC(sub_8212DDE0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8212DDE0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  Release(g, At<ScreenObject>(ctx.r3.u32));
}

// ScreenObject::~ScreenObject: r3 the object.
extern "C" REX_FUNC(sub_82131B98) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82131B98(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ScreenObject* object = At<ScreenObject>(ctx.r3.u32);
  Release(g, object);
  g.Call(sub_82131B28, object->uv_map);  // UvMap::~UvMap
}
