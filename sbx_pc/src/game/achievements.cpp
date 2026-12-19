// Achievements: after a race, which of the game's 27 achievements it earned,
// and their write to the system (--native_front_end, defined in
// title_screen.cpp).

#include "base/settings.h"
#include "game/front_end_screens.h"
#include "game/menu.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::Achievement;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

// Achievements::AllBeaten: every listed data-table item beaten at least once.
template <typename Item>
bool AllBeaten(const Item* items, uint32_t count) {
  const game::SaveData* save = game::SaveDataOf(0);
  for (uint32_t i = 0; i < count; i++) {
    if (uint16_t(save->item_results[uint32_t(items[i])].wins) == 0) {
      return false;
    }
  }
  return true;
}

// Achievements::BeatsCourseTime: the time beats the target of the course's
// entry (the first that matches).
bool BeatsCourseTime(int32_t course, uint32_t time) {
  for (const game::CourseTarget& target : game::kCourseTargets) {
    if (target.course == course) {
      return game::race_states::TimeLess(time, target.time);
    }
  }
  return false;
}

// One achievement's test. Kind 0 by data-table items beaten, kind 1 by the
// race's course time, kind 2 by the player's count of network wins.
bool Earned(Guest& g, const Achievement& achievement, uint32_t index) {
  const uint32_t id = achievement.id;
  if (id >= Achievement::kFirstItem && id <= Achievement::kLastItem) {
    if (id == Achievement::kNineItems) {
      static constexpr uint32_t kItems[] = {383, 384, 385, 386, 387, 388, 389, 390, 391};
      return AllBeaten(kItems, 9);
    }
    if (id == Achievement::kThreeItems) {
      static constexpr uint32_t kItems[] = {393, 394, 395};
      return AllBeaten(kItems, 3);
    }
    // Ids 2 to 16 in order; 9 and 13 are the lists above.
    static constexpr uint32_t kItemById[] = {376, 377, 378, 381, 379, 380, 382, 0,
                                             391, 396, 392, 0,   397, 398, 399};
    const uint32_t item = kItemById[id - Achievement::kFirstItem];
    return AllBeaten(&item, 1);
  }
  if (id >= Achievement::kFirstCourse && id <= Achievement::kLastCourse) {
    const int32_t course = int32_t(id - Achievement::kFirstCourse);
    game::RaceProgress* progress = *At<guest::ptr<game::RaceProgress>>(game::kRaceProgress);
    game::CourseRoute& route = progress->Route();
    if (int32_t(route.course) != course) {
      return false;
    }
    return BeatsCourseTime(route.course, progress->Result(0).time);
  }
  if (id >= Achievement::kFirstCount && id <= Achievement::kLastCount) {
    const int32_t slot = int32_t(g.Call(sub_8209F750, 0u));  // Players::SignedInSlot
    if (slot < 0) {
      return false;
    }
    const uint32_t wins = *Element<u32_be>(game::kNetworkWins, uint32_t(slot));
    return wins + 1 >= game::kAchievementThresholds[index];
  }
  return false;
}

}  // namespace

// Achievements::Check: earned[i] 1 for each achievement of `kind` the race
// earned. True when any was.
bool game::AchievementsCheck(Guest& g, uint32_t kind, u32_be* earned) {
  bool any = false;
  for (uint32_t i = 0; i < Achievement::kCount; i++) {
    const Achievement& achievement = kAchievements[i];
    earned[i] = 0;
    if (achievement.kind != kind) {
      continue;
    }
    if (Earned(g, achievement, i)) {
      earned[i] = 1;
      any = true;
    }
  }
  return any;
}

// Achievements::Write: each earned achievement written for the player on its
// own (XUserWriteAchievements, with its own overlapped record).
void game::AchievementsWrite(Guest& g, const u32_be* earned) {
  AchievementWrite* writes = At<AchievementWrite>(kAchievementWrites);
  for (uint32_t i = 0; i < Achievement::kCount; i++) {
    if (earned[i] == 0) {
      continue;
    }
    AchievementWrite& write = writes[i];
    write.player = *At<u32_be>(kPlayerEntryIndex);
    write.id = kAchievements[i].id;
    g.Call(sub_82292898, 1u, &write, kAchievementOverlapped + i * kOverlappedBytes);
  }
}

#define SBX_ACHIEVEMENTS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// Time::Less
extern "C" REX_FUNC(sub_820FF858) {
  SBX_ACHIEVEMENTS_FALLBACK(sub_820FF858)
  ctx.r3.u64 = game::race_states::TimeLess(*At<u32_be>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// Achievements::AllBeaten
extern "C" REX_FUNC(sub_8228DA80) {
  SBX_ACHIEVEMENTS_FALLBACK(sub_8228DA80)
  ctx.r3.u64 = AllBeaten(At<u32_be>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// Achievements::BeatsCourseTime
extern "C" REX_FUNC(sub_8228DAF8) {
  SBX_ACHIEVEMENTS_FALLBACK(sub_8228DAF8)
  ctx.r3.u64 =
      BeatsCourseTime(*At<guest::i32_be>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// Achievements::Check
extern "C" REX_FUNC(sub_8228DB70) {
  SBX_ACHIEVEMENTS_FALLBACK(sub_8228DB70)
  ctx.r3.u64 = game::AchievementsCheck(g, ctx.r3.u32, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// Achievements::Write
extern "C" REX_FUNC(sub_8228DE18) {
  SBX_ACHIEVEMENTS_FALLBACK(sub_8228DE18)
  game::AchievementsWrite(g, At<u32_be>(ctx.r3.u32));
}
