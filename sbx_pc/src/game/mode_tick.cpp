// Small helpers Modes::Tick and mode changes call (--native_mode_tick):
// screen fades, sign-in watch, scene target mode, presence, lstrcmpA.

#include "game/mode_tick.h"

#include "base/settings.h"
#include "game/menu.h"
#include "game/race_setup.h"

SBX_SETTING_BOOL(native_mode_tick, true, "Overrides", "Race", "Mode tick helpers.");

namespace {

using game::ScreenFades;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_mode_tick); }

ScreenFades& Fades() { return *At<ScreenFades>(game::kScreenFades); }

// Billboards::BuildVertices writes one half while the other is drawn.
struct BillboardRing {
  u32_be half;
  u32_be count;
};
constexpr uint32_t kBillboardRing = 0x82694D78;

// SignInWatch::Update runs every pass of Modes::Tick.
struct SignInWatch {
  static constexpr int kChecks = 7;

  u32_be state;           // 0 watching (CheckIdle), else a prompt's handler.
  u32_be checks[kChecks];  // 1: off in this mode (Modes::SetChecks).
};
GUEST_SIZE(SignInWatch, 32);
constexpr uint32_t kSignInWatch = 0x826AA81C;
// Set when player 0's save is to be made again at the next mode change.
constexpr uint32_t kRemakeSave = 0x826AA850;

constexpr uint32_t kSignedInUsers = 0x826B7414;  // A bit per user.
constexpr uint32_t kPlayerUsers = 0x826AA884;    // Each player's controller's user.
constexpr uint32_t kUsers = 4;

// The scene's 1024 x 576 target. sub_8209B3D0 turns its mode into passes.
struct SceneTarget {
  uint8_t unknown_0[28];
  u32_be mode;
};
GUEST_OFFSET(SceneTarget, mode, 28);
constexpr uint32_t kSceneTarget = 0x8265CD6C;  // Pointer.

constexpr uint32_t kRaceData = 0x826B580C;  // Pointer.

SignInWatch& Watch() { return *At<SignInWatch>(kSignInWatch); }

void SetAllChecks(uint32_t off) {
  for (u32_be& check : Watch().checks) {
    check = off;
  }
}

// Billboards::FlipRing
void FlipBillboardRing() {
  BillboardRing& ring = *At<BillboardRing>(kBillboardRing);
  const uint32_t half = ring.half;
  ring.count = 0;
  ring.half = half == 0 ? 1 : 0;
}

// SignInWatch::OnModeChange
void SignInWatchOnModeChange(Guest& g) {
  if (*At<i32_be>(kRemakeSave) == 1) {
    g.Call(sub_82105748, 0u);  // SaveData::Delete
    g.Call(sub_82105938, 0u);  // SaveData::Create
  }
  Watch().state = 0;
  SetAllChecks(0);
  *At<u32_be>(kRemakeSave) = 0;
}

// Players::SignedInSlot: the user's index among the signed-in users, or -1.
int32_t SignedInSlot(uint32_t player) {
  const uint32_t signed_in = *At<u32_be>(kSignedInUsers);
  int32_t slot = 0;
  for (uint32_t user = 0; user < kUsers; user++) {
    if ((signed_in >> user & 1) == 0) {
      continue;
    }
    if (user == uint32_t(*guest::Element<u32_be>(kPlayerUsers, player))) {
      return slot;
    }
    slot++;
  }
  return -1;
}

// Modes::SetSceneTargetMode
void SetSceneTargetMode(uint32_t type) {
  uint32_t mode = 0;
  switch (type) {
    case 1:
      mode = 1;
      break;
    case 3:
      mode = 3;
      break;
    case 2:
    case 5:
    case 6:
    case 7:
    case 8:
    case 12:
      mode = 4;
      break;
    default:
      break;
  }
  At<SceneTarget>(*At<u32_be>(kSceneTarget))->mode = mode;
}

// Modes::SetChecks: type 1 (the race) goes by the play mode and the stage.
void SetChecks(Guest& g, int32_t type) {
  u32_be* checks = Watch().checks;
  if (type == 1) {
    game::RaceData* race = At<game::RaceData>(*At<u32_be>(kRaceData));
    guest::StackFrame frame(g.ctx, 176);
    const uint32_t stage_address = frame.Local(80);
    g.Call(sub_820FFED8, stage_address, &race->stages, -1);  // Stages::Copy
    const uint32_t play_mode = At<game::RaceData>(*At<u32_be>(kRaceData))->play_mode;
    if (play_mode == 0) {
      checks[4] = 1;
      checks[5] = 1;
      checks[6] = 1;
      checks[0] = 1;
      checks[1] = 1;
      checks[2] = 0;
      checks[3] = 0;
      return;
    }
    SetAllChecks(0);
    if (play_mode == game::RaceData::kPlaySystemLink) {
      if (At<game::Stage>(stage_address)->unknown_0 == 1) {
        checks[5] = 1;
        checks[6] = 1;
      }
      return;
    }
    checks[4] = 1;
    checks[5] = 1;
    checks[6] = 1;
    return;
  }
  const bool menus = type == 2 || type == 3 || (type >= 5 && type <= 10) || type == 12;
  if (menus) {
    SetAllChecks(0);
    checks[4] = 1;
    checks[5] = 1;
    checks[6] = 1;
    return;
  }
  SetAllChecks(1);  // Type 4 and any other.
}

// lstrcmpA: CompareStringA less 2, with a byte compare when that fails.
int32_t Lstrcmp(Guest& g, uint32_t first, uint32_t second) {
  const int32_t compared = int32_t(g.Call(sub_82294B20, 0u, first, -1, second, -1));  // CompareStringA
  if (compared != 0) {
    return compared - 2;
  }
  if (first == 0) {
    return second != 0 ? -1 : 0;
  }
  if (second == 0) {
    return 1;
  }
  const uint8_t* a = At<uint8_t>(first);
  const uint8_t* b = At<uint8_t>(second);
  for (;; a++, b++) {
    const int32_t difference = int32_t(*a) - int32_t(*b);
    if (*a == 0 || difference != 0) {
      return difference;
    }
  }
}

// Presence::SetForMode: player 0's presence through XUserSetContextEx's
// wrapper. Type 1 (the race) sets nothing.
void SetPresenceForMode(Guest& g, uint32_t type) {
  constexpr uint32_t kContextMode = 0;
  constexpr uint32_t kContextPresence = 0x8001;
  const uint32_t user = *At<u32_be>(kPlayerUsers);
  int32_t mode_context = -1;  // -1: context 0 left alone.
  uint32_t presence = 1;
  switch (type) {
    case 1:
      return;
    case 2:
    case 3:
    case 5:
    case 9:
      mode_context = 0;
      break;
    case 6:
      mode_context = 1;
      break;
    case 7:
      mode_context = 2;
      break;
    case 8:
      mode_context = 4;
      break;
    case 12:
      mode_context = 3;
      break;
    default:
      presence = 0;  // 4, 10, 11 and any other.
      break;
  }
  // The wrapper also reads r8, left as the caller had it.
  if (mode_context >= 0) {
    g.Call(sub_822929B0, user, kContextMode, uint32_t(mode_context));
  }
  g.Call(sub_822929B0, user, kContextPresence, presence);
}

struct ColorRect {
  uint8_t unknown_0[64];
  u32_be kind;  // 0 flat (ColorRect::RecordFlat), 1 never seen.
};
GUEST_OFFSET(ColorRect, kind, 64);

}  // namespace

namespace game {

// ScreenFades::FadeIn: the other layer is cleared.
void ScreenFadesFadeIn(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer) {
  ScreenFades& fades = Fades();
  fades.in_duration[layer] = passes;
  fades.in_count[layer] = passes;
  fades.out_count[layer] = 0;
  fades.alpha[layer] = 0;
  fades.colors[layer] = {red, green, blue};
  const uint32_t other = layer == 0 ? 1 : 0;
  fades.in_count[other] = 0;
  fades.out_count[other] = 0;
  fades.alpha[other] = 0;
}

// ScreenFades::FadeOut: the other layer is left as it is.
void ScreenFadesFadeOut(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer) {
  ScreenFades& fades = Fades();
  fades.colors[layer] = {red, green, blue};
  fades.out_count[layer] = passes;
  fades.out_duration[layer] = passes;
  fades.in_count[layer] = 0;
  fades.alpha[layer] = 0;
}

}  // namespace game

#define SBX_MODE_TICK_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!On()) {                       \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// ScreenFades::Init
extern "C" REX_FUNC(sub_8209CF08) {
  SBX_MODE_TICK_FALLBACK(sub_8209CF08)
  Fades() = ScreenFades{};
}

// ActionMappers::SetBlocked
extern "C" REX_FUNC(sub_8209F450) {
  SBX_MODE_TICK_FALLBACK(sub_8209F450)
  for (int player = 0; player < game::kPlayers; player++) {
    guest::Element<game::MapperEntry>(game::kMapperEntries, player)->blocked = ctx.r3.s32;
  }
}

// Billboards::FlipRing
extern "C" REX_FUNC(sub_8209BE38) {
  SBX_MODE_TICK_FALLBACK(sub_8209BE38)
  FlipBillboardRing();
}

// ScreenFades::FadeIn and FadeOut: r3 the passes, r4 to r6 the color, r7
// the layer. r3 is left as it came.
extern "C" REX_FUNC(sub_8209D158) {
  SBX_MODE_TICK_FALLBACK(sub_8209D158)
  game::ScreenFadesFadeIn(ctx.r3.s32, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32);
}

extern "C" REX_FUNC(sub_8209D1E8) {
  SBX_MODE_TICK_FALLBACK(sub_8209D1E8)
  game::ScreenFadesFadeOut(ctx.r3.s32, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32);
}

// SignInWatch::OnModeChange
extern "C" REX_FUNC(sub_8209E920) {
  SBX_MODE_TICK_FALLBACK(sub_8209E920)
  SignInWatchOnModeChange(g);
}

// Players::SignedInSlot
extern "C" REX_FUNC(sub_8209F750) {
  SBX_MODE_TICK_FALLBACK(sub_8209F750)
  ctx.r3.s64 = SignedInSlot(ctx.r3.u32);
}

// Modes::SetSceneTargetMode: r4 the type.
extern "C" REX_FUNC(sub_821068C8) {
  SBX_MODE_TICK_FALLBACK(sub_821068C8)
  SetSceneTargetMode(ctx.r4.u32);
}

// Modes::SetSceneTargetMode's type 3 (reached only from its switch).
extern "C" REX_FUNC(sub_82106900) {
  SBX_MODE_TICK_FALLBACK(sub_82106900)
  SetSceneTargetMode(3);
}

// Modes::SetChecks: r4 the type.
extern "C" REX_FUNC(sub_821069F0) {
  SBX_MODE_TICK_FALLBACK(sub_821069F0)
  SetChecks(g, ctx.r4.s32);
}

// lstrcmpA
extern "C" REX_FUNC(sub_82293B78) {
  SBX_MODE_TICK_FALLBACK(sub_82293B78)
  ctx.r3.s64 = Lstrcmp(g, ctx.r3.u32, ctx.r4.u32);
}

// Presence::SetForMode
extern "C" REX_FUNC(sub_82290868) {
  SBX_MODE_TICK_FALLBACK(sub_82290868)
  SetPresenceForMode(g, ctx.r3.u32);
}

// ColorRect::Record: r4 to r9 passed on as they came.
extern "C" REX_FUNC(sub_8217A260) {
  SBX_MODE_TICK_FALLBACK(sub_8217A260)
  const uint32_t kind = At<ColorRect>(ctx.r3.u32)->kind;
  if (kind == 0) {
    g.Call(sub_821783C0);  // ColorRect::RecordFlat, every argument as it came
  } else if (kind == 1) {
    g.Call(sub_821787A8);
  }
}
