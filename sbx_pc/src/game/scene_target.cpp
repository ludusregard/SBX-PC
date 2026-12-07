// Scene target: its bound targets recorded.

#include "base/settings.h"
#include "game/guest_types.h"

SBX_SETTING_BOOL(native_scene_target, true, "Overrides", "Scene", "Scene target bound targets.");

namespace {

constexpr uint32_t kTargetRecorder = 0x8265CD6C;

}  // namespace

// SceneTarget::RecordBoundTargets (sub_8209B178). The recorder (sub_8209AF68) is still
// recompiled.
extern "C" REX_FUNC(sub_8209B178) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_scene_target)) {
    __imp__sub_8209B178(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  g.Call(sub_8209AF68, *guest::At<guest::u32_be>(kTargetRecorder), ctx.r3.u32, ctx.r4.u32);
}
