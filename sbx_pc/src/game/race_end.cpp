// Race end: results, course records, stats,
// achievements and the replay's input recordings. Also RaceMode::ModeAfterRace.
//
// A course record keeps ten slots in a linked list ordered by total time:
// first at +44, free list at +40, count at +48.
//
// Achievements, stats, the save data look-up and replay keep stay recompiled.

#include "base/integer_ops.h"
#include "game/career.h"
#include "game/course_tables.h"
#include "game/front_end_screens.h"
#include "game/race_states.h"

#include "base/settings.h"
#include "game/mode_tick.h"
#include "game/online_requests.h"
#include "game/race_event.h"
#include "game/race_setup.h"
#include "game/replay_snapshots.h"
#include "game/save_data.h"
#include "game/vehicle.h"
#include "renderer/buffers.h"


namespace game::race_states {

using guest::AddressOf;
using guest::At;
using guest::Guest;

namespace {

// Read-only word: 0.
constexpr uint32_t kNoTime = 0x820068BC;

constexpr int32_t kRecordSlots = 10;

RaceData* TheRaceData() { return At<RaceData>(*At<u32_be>(kRaceData)); }

// By guest address, as the original's arithmetic.
CourseSlot* SlotAt(CourseRecord* record, int32_t index) {
  return guest::Element<CourseSlot>(AddressOf(record), uint32_t(index));
}
uint32_t EntryAddress(CourseRecord* record, int32_t index) {
  return AddressOf(record->entries) + uint32_t(sizeof(CourseEntry)) * uint32_t(index);
}

CourseSlot* SlotAtPosition(CourseRecord* record, uint32_t position) {
  CourseSlot* slot = SlotAt(record, record->unknown_44);
  for (; position != 0; position--) {
    slot = SlotAt(record, slot->next);
  }
  return slot;
}

i16_be* LinkTo(CourseRecord* record, int32_t position) {
  if (position == 0) {
    return &record->unknown_44;
  }
  return &SlotAtPosition(record, uint32_t(position - 1))->next;
}

uint32_t SaveDataOf(Guest& g, uint32_t player) {
  return AddressOf(game::SaveDataOf(player));
}

}  // namespace

// CourseEntry::Clear
void CourseEntryClear(CourseEntry* entry) {
  for (u32_be& word : entry->words) {
    word = 0;
  }
  entry->times[0] = uint32_t(*At<u32_be>(kNoTime));
  entry->times[1] = uint32_t(*At<u32_be>(kNoTime));
}

// CourseRecord::Link: links the first free slot in at `position`.
void CourseRecordLink(CourseRecord* record, int16_t position) {
  i16_be* link = LinkTo(record, position);
  const uint16_t free = uint16_t(record->unknown_40);
  CourseSlot* slot = SlotAt(record, int16_t(free));
  record->unknown_40 = uint16_t(slot->next);
  // Both stores kept as the original does them.
  slot->next = int16_t(free);
  slot->next = int16_t(*link);
  *link = int16_t(free);
  record->unknown_48 = uint16_t(record->unknown_48 + 1);
}

// CourseRecord::Unlink: moves the slot at `position` to the free list.
void CourseRecordUnlink(CourseRecord* record, uint32_t position) {
  i16_be* link = LinkTo(record, int32_t(position));
  const uint16_t index = uint16_t(*link);
  CourseSlot* slot = SlotAt(record, int16_t(index));
  const int16_t next = slot->next;
  slot->next = int16_t(index);
  *link = next;
  const int16_t self = slot->next;
  const uint16_t free = record->unknown_40;
  record->unknown_40 = uint16_t(self);
  slot->next = int16_t(free);
  record->unknown_48 = uint16_t(record->unknown_48 - 1);
}

// CourseRecord::Insert
void CourseRecordInsert(Guest& g, CourseRecord* record, uint32_t entry, uint32_t position) {
  CourseRecordLink(record, int16_t(position));
  const CourseSlot* slot = SlotAtPosition(record, position);
  renderer::Memcpy(g, EntryAddress(record, int16_t(slot->index)), entry,
         uint32_t(sizeof(CourseEntry)));  // memcpy
}

// CourseRecord::Place
uint32_t CourseRecordPlace(Guest& g, CourseRecord* record, uint32_t time) {
  uint32_t place = 0;
  if (uint32_t(int32_t(int16_t(record->unknown_48))) == 0) {
    return 0;
  }
  for (uint32_t position = 0;;) {
    const CourseSlot* slot = SlotAtPosition(record, position);
    const CourseEntry* entry = At<CourseEntry>(EntryAddress(record, int16_t(slot->index)));
    const uint32_t total = TimeAdd(g, entry->times[0], entry->times[1]);
    if (TimeLess(time, total)) {
      return place;
    }
    position++;
    place = position;
    if (!(position < uint32_t(int32_t(int16_t(record->unknown_48))))) {
      return place;
    }
  }
}

// CourseRecord::Add: returns the place; a first place also keeps its laps.
int32_t CourseRecordAdd(Guest& g, CourseRecord* record, uint32_t entry, uint32_t best) {
  const CourseEntry* added = At<CourseEntry>(entry);
  const uint32_t total = TimeAdd(g, added->times[0], added->times[1]);
  const int32_t place = int32_t(CourseRecordPlace(g, record, total));
  if (place == 0) {
    renderer::Memcpy(g, AddressOf(&record->block), best, uint32_t(sizeof(LapRecord)));  // memcpy
  }
  if (place < kRecordSlots) {
    if (record->unknown_48 == kRecordSlots) {
      CourseRecordUnlink(record, kRecordSlots - 1);
    }
    CourseRecordInsert(g, record, entry, uint32_t(place));
  }
  return place;
}

// CourseRecords::Save: stage types 1 and 3 only, indexed by course and traffic.
void CourseRecordsSave(Guest& g, CourseRecords* records, RaceData* race) {
  const uint32_t stages = AddressOf(&race->stages);
  const int32_t course = race->course;
  const uint32_t no_traffic = race->racers.unknown_444768[2] == 0 ? 1 : 0;
  const int32_t type = int32_t(At<Stages>(stages)->StageAt(-1).unknown_0);  // Stages::Type
  if ((type == 1 || type == 3) && !game::courses::HasSaveRecords(course)) {
    // No slot in the save (an added course): kept beside it.
    game::courses::StoreRecord(course, no_traffic != 0, At<Stages>(stages)->course);
  } else if (type == 1 || type == 3) {
    const uint32_t to = AddressOf(records->records) +
                        uint32_t(sizeof(CourseRecord)) * (uint32_t(course) * 2 + no_traffic);
    renderer::Memcpy(g, to, AddressOf(&At<Stages>(stages)->course), uint32_t(sizeof(CourseRecord)));  // memcpy
  }
}

// RaceStates::OnRaceEnd
void OnRaceEnd(Guest& g, RaceStates* states) {
  RaceData* race = TheRaceData();
  if ((race->camera_flags & RaceFlags::kReplay) == 0) {
    game::RaceEntriesAdd(g, &race->entries, guest::AddressOf(&states->progress->entry));  // RaceEntries::Add
    const int32_t mode = int32_t(TheRaceData()->race_mode);
    // Passed to recompiled functions, so on the guest stack.
    guest::StackFrame frame(g.ctx, 272);
    const uint32_t entry_address = frame.Local(80);
    const uint32_t achievements = frame.Local(112);
    int32_t kind = -1;  // Achievement kind to check, -1 for none.
    if (mode == 0 || mode == 4) {
      RaceData* data = TheRaceData();
      CourseRecord* course = &At<Stages>(AddressOf(&data->stages))->course;
      CourseEntry* entry = At<CourseEntry>(entry_address);
      CourseEntryClear(entry);
      RaceProgress* progress = states->progress;
      const RaceEntryPart& winner = progress->entry.parts[0];
      entry->times[0] = uint32_t(winner.time);
      entry->words[3] = uint32_t(winner.track_hits);
      entry->words[4] = uint32_t(winner.car_hits);
      entry->times[1] = uint32_t(winner.laps[0].unknown_64);
      const RacerRecord* record = guest::Element<RacerRecord>(
          AddressOf(TheRaceData()->racers.records), winner.unknown_0);
      entry->words[0] = uint32_t(record->car.car_id);
      entry->words[1] = *At<u32_be>(AddressOf(data->unknown_28));
      entry->words[2] = uint32_t(data->course_variant);
      states->progress->entry.parts[0].place = int32_t(CourseRecordPlace(g, course, winner.time));
      CourseRecordAdd(g, course, entry_address, AddressOf(&states->progress->entry.parts[0].laps[0]));
      SaveData* save = At<SaveData>(SaveDataOf(g, 0));
      CourseRecordsSave(g, &save->course_records, TheRaceData());
      kind = 1;
    } else if (mode == 2 || mode == 3) {
      const uint32_t save = SaveDataOf(g, 0);
      game::StatsAddRaceResult(g, At<game::SaveData>(save), At<game::RaceData>(uint32_t(*At<u32_be>(kRaceData))));  // Stats::AddRaceResult
      kind = 0;
    } else if (mode == 7) {
      kind = 1;
    } else if (mode == 8) {
      const Vehicle* vehicle = VehicleGet(states->progress->entry.unknown_3924 == 1 ? 0 : 1);
      RaceProgress* progress = states->progress;
      u16_be* place = reinterpret_cast<u16_be*>(&progress->unknown_7244);
      place[0] = vehicle->route_position.section;
      place[1] = vehicle->route_position.slice;
    }
    if (kind != -1) {
      if (game::AchievementsCheck(g, kind, At<guest::u32_be>(achievements)) == 1) {  // Achievements::Check
        game::AchievementsWrite(g, At<guest::u32_be>(achievements));                  // Achievements::Write
      }
    }
    const uint32_t save = TheRaceData()->play_mode == game::RaceData::kPlayCareer ? SaveDataOf(g, 0) : 0;
    game::KeepReplay(g, *At<game::Replay>(*At<u32_be>(game::kReplay)), *TheRaceData(),
                     *At<game::InputRecordings>(*At<u32_be>(game::kInputRecordings)),
                     save != 0 ? At<SaveData>(save) : nullptr, false);
  }
  TheRaceData()->camera_flags &= ~RaceFlags::kInputReplayed;
  TheRaceData()->camera_flags &= ~RaceFlags::kHudShown;
  TheRaceData()->camera_flags &= ~RaceFlags::kPaused;
}

// --- RaceMode::ModeAfterRace ---

namespace {

constexpr uint32_t kTitleReturn = 0x8262644C;  // 1 when the race was the title's.
constexpr uint32_t kSession = 0x8280FE38;      // The system link session, or 0.
constexpr int32_t kFadeInPasses = 5;           // [0x82001BE4]
constexpr uint32_t kRaceModeLink = 7;  // RaceData::race_mode with a session.
constexpr int32_t kEndingA = 6;  // sub_821166F0 results that play an ending.
constexpr int32_t kEndingB = 8;
constexpr int32_t kNoEvent = -1;
constexpr int32_t kLastDay = 999;

// Career::UpdateLocation (probably): save +6108 14..19 map to locations 4..9,
// else 4. The location is handed on by address from the original's 96-byte
// frame (+80).
void UpdateSaveLocation(Guest& g, const SaveData* save) {
  guest::StackFrame frame(g.ctx, 96);
  i32_be* location = At<i32_be>(frame.Local(80));
  const uint32_t place = save->unknown_6108;
  *location = place >= 14 && place <= 19 ? int32_t(place) - 10 : 4;
  game::race_event::UpdateLocation(g, location);
}

// Sets up the boot mode to play an ending's two movies, then mode 9.
void PlayEnding(uint32_t first, uint32_t second) {
  BootMovies* movies = At<BootMovies>(game::kBootMovies);
  for (u32_be& movie : movies->movies) {
    movie = BootMovies::kEnd;
  }
  movies->index = 0;
  movies->skippable = 1;
  movies->movies[0] = first;
  movies->movies[1] = second;
  movies->next_mode = ModeTypes::kType9;
}

}  // namespace

// RaceMode::ModeAfterRace. The answer starts as no change (its padding left
// as it was); a change is built in the original's 144-byte frame (+80) and
// copied whole, its padding bytes the frame's.
void ModeAfterRace(Guest& g, NextMode* answer) {
  guest::StackFrame frame(g.ctx, 144);
  answer->mode = 0;
  answer->change = 0;
  const auto change_to = [answer, &frame](uint32_t mode) {
    NextMode* built = At<NextMode>(frame.Local(80));
    built->mode = mode;
    built->change = 1;
    *answer = *built;
  };
  RaceData* race = TheRaceData();
  u32_be& flags = race->camera_flags;
  if ((flags & RaceFlags::kTitle) != 0) {
    *At<u32_be>(kTitleReturn) = 1;
    change_to(ModeTypes::kTitle);
    return;
  }
  if ((flags & RaceFlags::kSession) != 0) {
    OnlineMatchFree(g);  // Session::Free (probably)
    change_to(ModeTypes::kType12);
    return;
  }
  switch (race->play_mode) {
    case 0:
      game::ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
      *At<u32_be>(kTitleReturn) = 1;
      change_to(ModeTypes::kTitle);
      return;
    case 2:
      change_to(ModeTypes::kType6);
      return;
    case 3:
      change_to(ModeTypes::kType7);
      return;
    case 4:
      change_to(ModeTypes::kType8);
      return;
    case 5:
      change_to(race->race_mode == kRaceModeLink && *At<u32_be>(kSession) != 0
                    ? ModeTypes::kType12
                    : ModeTypes::kType10);
      return;
    case 6:
      change_to(ModeTypes::kType12);
      return;
    default:
      break;
  }
  SaveData* save = game::SaveDataOf(0);
  if (TheRaceData()->race_mode == 0 || TheRaceData()->race_mode == 1) {
    change_to(ModeTypes::kGarage);
    return;
  }
  const auto by_race_flags = [&]() {
    u32_be& race_flags = TheRaceData()->camera_flags;
    if ((race_flags & RaceFlags::kFlag8) != 0) {
      change_to(ModeTypes::kType9);
      race_flags = race_flags & ~RaceFlags::kFlag8;
    } else if ((race_flags & RaceFlags::kFlag10) != 0) {
      race_flags = race_flags & ~RaceFlags::kFlag10;
      UpdateSaveLocation(g, save);
      change_to(ModeTypes::kParkingArea);
    }
  };
  const int32_t event = int32_t(game::ProgressAfterRace(g, save));  // Career::NextEvent (probably)
  // Ending A plays unless the save's +117168 is set; ending B always.
  if (event == kEndingB || (event == kEndingA && save->unknown_117168 == 0)) {
    PlayEnding(uint32_t(event), uint32_t(event + 1));
    change_to(ModeTypes::kBoot);
    game::ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    game::ProgressCheckUnlocks(g, save);
    return;
  }
  if (event == kEndingA) {
    by_race_flags();
    save->unknown_119900 = kEndingA;
    return;
  }
  if (event != kNoEvent) {
    save->unknown_119900 = event;
    if (save->unknown_117168 == 0) {
      change_to(ModeTypes::kType9);
      return;
    }
    by_race_flags();
    return;
  }
  if ((flags & RaceFlags::kFlag8) != 0) {
    flags = flags & ~RaceFlags::kFlag8;
    if (TheRaceData()->play_mode == 1) {
      const int32_t day = game::SaveDataOf(0)->day;
      if (day <= kLastDay && day == 1) {
        change_to(ModeTypes::kGarage);
        return;
      }
    }
    change_to(ModeTypes::kType9);
    return;
  }
  if ((flags & RaceFlags::kFlag10) != 0) {
    flags = flags & ~RaceFlags::kFlag10;
    UpdateSaveLocation(g, save);
    change_to(ModeTypes::kParkingArea);
    return;
  }
  change_to(ModeTypes::kType9);
}

// The reward band for a money gap (have - target): a lead pays less, a
// deficit more. In percent.
int32_t GapPercent(int32_t gap) {
  if (gap < 0) {
    if (gap <= -10000) return 200;
    if (gap <= -5000) return 150;
    if (gap <= -3000) return 130;
    if (gap <= -1000) return 110;
    return 100;
  }
  if (gap >= 10000) return 70;
  if (gap >= 5000) return 80;
  if (gap >= 3000) return 90;
  if (gap >= 1000) return 95;
  return 100;
}

// RaceEnd::AddReward (probably): the race's entries counted until the first
// unused one, by side (+3924: 1 or 2); the side's (`first_side` picks side 1)
// wins and its parts' +784 totals give a rate, the rate a multiplier, the
// money gap to `target` a percentage; the reward is added to the tally's
// money and returned.
int32_t AddReward(RewardTally* tally, RaceEntries* entries, bool first_side, int32_t target) {
  int32_t counted = 0, side_1 = 0, side_2 = 0;
  uint32_t total_1 = 0, total_2 = 0;  // Wrapping as the game's adds.
  for (int32_t i = 0; i < int32_t(entries->unknown_381792); i++) {
    RaceEntry* entry = RaceEntriesAt(entries, i);
    if (entry->unknown_3920 == 0) {
      break;
    }
    if (int32_t(entry->unknown_3924) == 1) {
      side_1++;
    } else if (int32_t(entry->unknown_3924) == 2) {
      side_2++;
    }
    total_1 += int32_t(entry->parts[0].unknown_784);
    total_2 += int32_t(entry->parts[1].unknown_784);
    counted++;
  }
  const int32_t wins = first_side ? side_1 : side_2;
  const int32_t total = int32_t((first_side ? total_1 : total_2) * 100u);
  const int32_t rate = base::Divide(base::Divide(total, 12000), counted);
  int32_t multiplier;
  if (rate == 100) {
    multiplier = 150;
  } else if (rate >= 80) {
    multiplier = 130;
  } else if (rate >= 60) {
    multiplier = 110;
  } else {
    multiplier = 100;
  }
  const int32_t bonus = (side_1 > side_2) == first_side ? 300 : 0;
  const int32_t money = tally->money;
  const uint32_t product = (uint32_t(wins) * 100u + uint32_t(bonus)) *
                           uint32_t(GapPercent(int32_t(uint32_t(money) - uint32_t(target)))) * uint32_t(multiplier);
  const int32_t reward = base::Divide(int32_t(product), 10000);
  tally->races = tally->races + counted;
  tally->money = money + reward;
  return reward;
}

}  // namespace game::race_states

// --- Hooks ---

namespace {

using guest::At;
using guest::Guest;
namespace rs = game::race_states;

}  // namespace

#define SBX_RACE_END_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

// RaceMode::ModeAfterRace: r3 the answer (r4 the mode, not read). Returns
// the answer.
extern "C" GUEST_FUNC(sub_8214F490) {
  SBX_RACE_END_FALLBACK(sub_8214F490)
  const uint32_t answer = ctx.r3.u32;
  rs::ModeAfterRace(g, At<game::NextMode>(answer));
  ctx.r3.u64 = answer;
}

// Career::UpdateLocation (probably): r3 the save.
extern "C" GUEST_FUNC(sub_821115C0) {
  SBX_RACE_END_FALLBACK(sub_821115C0)
  rs::UpdateSaveLocation(g, At<game::SaveData>(ctx.r3.u32));
}

// RaceEnd::AddReward: r3 the tally, r4 the race entries, r5 the side
// (not 0: side 1), r6 the target money. Returns the reward.
extern "C" GUEST_FUNC(sub_82105B60) {
  SBX_RACE_END_FALLBACK(sub_82105B60)
  ctx.r3.s64 = rs::AddReward(At<rs::RewardTally>(ctx.r3.u32), At<game::RaceEntries>(ctx.r4.u32),
                             ctx.r5.u32 != 0, ctx.r6.s32);
}

// CourseEntry::Clear: r3 the entry.
extern "C" GUEST_FUNC(sub_82105D58) {
  SBX_RACE_END_FALLBACK(sub_82105D58)
  rs::CourseEntryClear(At<game::CourseEntry>(ctx.r3.u32));
}

// CourseRecords::Save: r3 the save's records, r4 the race data.
extern "C" GUEST_FUNC(sub_82105DA8) {
  SBX_RACE_END_FALLBACK(sub_82105DA8)
  rs::CourseRecordsSave(g, At<game::CourseRecords>(ctx.r3.u32), At<game::RaceData>(ctx.r4.u32));
}

// CourseRecord::Link: r3 the record, r4 the position.
extern "C" GUEST_FUNC(sub_82105EF0) {
  SBX_RACE_END_FALLBACK(sub_82105EF0)
  rs::CourseRecordLink(At<game::CourseRecord>(ctx.r3.u32), int16_t(ctx.r4.u32));
}

// CourseRecord::Unlink: r3 the record, r4 the position.
extern "C" GUEST_FUNC(sub_82105F58) {
  SBX_RACE_END_FALLBACK(sub_82105F58)
  rs::CourseRecordUnlink(At<game::CourseRecord>(ctx.r3.u32), ctx.r4.u32);
}

// CourseRecord::Insert: r3 the record, r4 the entry, r5 the position.
extern "C" GUEST_FUNC(sub_82105FC0) {
  SBX_RACE_END_FALLBACK(sub_82105FC0)
  rs::CourseRecordInsert(g, At<game::CourseRecord>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// CourseRecord::Place: r3 the record, r4 a total time. Returns the place.
extern "C" GUEST_FUNC(sub_82106030) {
  SBX_RACE_END_FALLBACK(sub_82106030)
  ctx.r3.u64 = rs::CourseRecordPlace(g, At<game::CourseRecord>(ctx.r3.u32), ctx.r4.u32);
}

// CourseRecord::Add: r3 the record, r4 the entry, r5 the best's laps.
// Returns the place.
extern "C" GUEST_FUNC(sub_821060E0) {
  SBX_RACE_END_FALLBACK(sub_821060E0)
  ctx.r3.u64 = uint64_t(int64_t(
      rs::CourseRecordAdd(g, At<game::CourseRecord>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32)));
}

// RaceStates::OnRaceEnd: r3 the race states.
extern "C" GUEST_FUNC(sub_821623A8) {
  SBX_RACE_END_FALLBACK(sub_821623A8)
  rs::OnRaceEnd(g, At<game::RaceStates>(ctx.r3.u32));
}
