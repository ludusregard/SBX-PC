// Scene target: its bound targets recorded.

#include "game/scene_target.h"

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/app_start_up.h"


namespace {

constexpr uint32_t kTargetRecorder = 0x8265CD6C;

}  // namespace

// SceneTarget::RecordBoundTargets (sub_8209B178), through the recorder's
// RecordTargets (sub_8209AF68).
void game::SceneTargetRecordBoundTargets(guest::Guest& g, uint32_t list, uint32_t word) {
  static_cast<void>(word);  // Passed on in r5 as well; the recorder reads two.
  game::SceneTargetRecordTargets(g, *guest::At<guest::u32_be>(kTargetRecorder), list);
}

extern "C" GUEST_FUNC(sub_8209B178) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::SceneTargetRecordBoundTargets(g, ctx.r3.u32, ctx.r4.u32);
}
