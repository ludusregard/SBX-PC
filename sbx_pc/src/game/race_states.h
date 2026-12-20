// The race state machine and the race progress (laps, hits, SP, time, end
// checks). Implemented in race_states.cpp, race_progress.cpp and race_end.cpp.

#pragma once

#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/race_camera.h"
#include "game/race_setup.h"
#include "game/track_route.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// RaceRacer::flags.
struct RacerFlags {
  static constexpr uint32_t kPlayer = 0x1;
  static constexpr uint32_t kFirstHuman = 0x4;   // A human car: its SP running out ends the race.
  static constexpr uint32_t kSecondHuman = 0x8;  // The second one (two players).
  static constexpr uint32_t kInStage = 0x10;
  static constexpr uint32_t kRestart = 0x20;
  static constexpr uint32_t kItem = 0x400;  // Has an item to use.
  static constexpr uint32_t kHeld = 0x1000;
  static constexpr uint32_t kHeld2 = 0x2000;
  static constexpr uint32_t kOut = 0x4000;  // No SP left.
};

// RaceData::camera_flags.
struct RaceFlags {
  static constexpr uint32_t kSettling = 0x1;  // The racers settle at a standing start.
  static constexpr uint32_t kFlag8 = 0x8;
  static constexpr uint32_t kFlag10 = 0x10;
  static constexpr uint32_t kHudShown = 0x20;
  static constexpr uint32_t kInputReplayed = 0x40;
  static constexpr uint32_t kReplay = 0x80;
  static constexpr uint32_t kStarted = 0x100;
  static constexpr uint32_t kStageOver = 0x800;
  static constexpr uint32_t kFlag1000 = 0x1000;
  static constexpr uint32_t kFlag2000 = 0x2000;
  static constexpr uint32_t kFlag4000 = 0x4000;
  static constexpr uint32_t kTitle = 0x8000;
  static constexpr uint32_t kSession = 0x10000;
  static constexpr uint32_t kPaused = 0x20000;
};

// A racer's progress slot.
struct ProgressEntry {
  static constexpr int kSections = 256;

  i32_be car_hit_hold;    // Ticks left before another hit by a car counts.
  i32_be track_hit_hold;  // Same for track hits.
  ptr<RaceRacer> racer;   // 0 for an empty slot.
  i16_be sections[kSections];  // Route sections passed, in order.
  i32_be section_count;
  i32_be unknown_528;  // The stage's word for the racer (2 once reset): how fast its SP drains.
  track_route::Place start;

  // Unchecked: the game uses index -1 (the racer's low half) on an empty list.
  i16_be& Section(int32_t index) {
    return *reinterpret_cast<i16_be*>(reinterpret_cast<uint8_t*>(sections) + 2 * index);
  }
};
GUEST_SIZE(ProgressEntry, 536);
GUEST_OFFSET(ProgressEntry, sections, 12);
GUEST_OFFSET(ProgressEntry, section_count, 524);
GUEST_OFFSET(ProgressEntry, start, 532);

// 256 signed halfwords (-1 once reset) and their count.
struct ProgressHalfwords {
  i16_be values[256];
  i32_be count;

  // As ProgressEntry::Section.
  i16_be& Value(int32_t index) {
    return *reinterpret_cast<i16_be*>(reinterpret_cast<uint8_t*>(values) + 2 * index);
  }
};
GUEST_SIZE(ProgressHalfwords, 516);

// The race progress at [0x826C7D90], made by RaceProgress::Create.
struct RaceProgress {
  static constexpr int kSlots = 4;

  i32_be records[10];  // Racers' records listed by the stage's set-up (-1 none).
  ProgressEntry entries[kSlots];
  RaceEntry entry;  // Laid out as the race data's; parts are the results.
  ProgressHalfwords race_sections;  // The sections any racer passed, in order.
  ProgressHalfwords path;           // The route's sections from the start to the end.
  track_route::Place start;
  f32_be length;             // Start to finish.
  f32_be lap_distances[15];  // Route distance where each lap ends.
  u32_be stage_checks;  // ProgressChecks, once a tick.
  u32_be racer_checks;  // ProgressChecks, per racer.
  u32_be unknown_7228;
  f32_be track_damage;  // Scales the SP a hit on the track costs.
  f32_be car_damage;    // Same for car hits.
  u32_be item;          // The item the HUD shows.
  u32_be unknown_7244;

  RaceEntryPart& Result(int32_t racer) { return entry.parts[racer]; }
  CourseRoute& Route() { return *reinterpret_cast<CourseRoute*>(entry.unknown_3892); }
  // The track walls read this as wall_mode.
  i32_be& StageType() { return entry.wall_mode; }
};
GUEST_SIZE(RaceProgress, 7248);
GUEST_OFFSET(RaceProgress, entries, 40);
GUEST_OFFSET(RaceProgress, entry, 2184);
GUEST_OFFSET(RaceProgress, race_sections, 6120);
GUEST_OFFSET(RaceProgress, path, 6636);
GUEST_OFFSET(RaceProgress, start, 7152);
GUEST_OFFSET(RaceProgress, length, 7156);
GUEST_OFFSET(RaceProgress, lap_distances, 7160);
GUEST_OFFSET(RaceProgress, stage_checks, 7220);
GUEST_OFFSET(RaceProgress, track_damage, 7232);
GUEST_OFFSET(RaceProgress, item, 7240);
constexpr uint32_t kRaceProgress = 0x826C7D90;  // Holds a RaceProgress pointer.

// RaceProgress::stage_checks and racer_checks.
struct ProgressChecks {
  // Once a tick.
  static constexpr uint32_t kDrainSp = 0x2;
  static constexpr uint32_t kItem = 0x8;
  static constexpr uint32_t kRank = 0x10;
  // For each racer.
  static constexpr uint32_t kTime = 0x1;
  static constexpr uint32_t kLaps = 0x4;
  static constexpr uint32_t kFinish = 0x10;
  static constexpr uint32_t kDamage = 0x80;
  static constexpr uint32_t kHits = 0x200 | 0x400 | 0x800;
  static constexpr uint32_t kLapHits = 0x200 | 0x400;
};

// Whether a check ends the race (or stage), and why.
struct RaceCheck {
  uint32_t ended = 0;
  uint32_t reason = 0;
};

namespace race_states {

// --- Times (race_progress.cpp) ---
// Time word: bit 31 sign, minutes 15 bits at 16, seconds 6 bits at 10, ms 10 bits.
int32_t TimeMilliseconds(uint32_t time);
uint32_t TimeAdd(guest::Guest& g, uint32_t a, uint32_t b);
uint32_t TimeSub(guest::Guest& g, uint32_t a, uint32_t b);
bool TimeLess(uint32_t a, uint32_t b);
bool TimeGreater(uint32_t a, uint32_t b);

// --- The route's sections ---
int32_t SectionBefore(int32_t section, int32_t target);
bool SectionBeside(int32_t section, int32_t target);
bool SectionsJoin(int32_t from, int32_t to, int32_t* link, int32_t* joined);
bool PlaceNotAfter(const track_route::Place& a, const track_route::Place& b);
bool MapToSection(guest::Guest& g, int32_t section, track_route::Place* place);

// --- The progress ---
RaceProgress* CreateProgress(guest::Guest& g);
void ResetProgress(guest::Guest& g, RaceProgress* progress);
void SetChecks(RaceProgress* progress, int32_t kind, uint32_t stage_type, uint32_t stage_word);
void ReleaseRacers(guest::Guest& g, RaceProgress* progress);
void TickFraction(guest::Guest& g, RaceProgress* progress, int32_t racer, uint32_t* time);
RaceCheck FollowRoute(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck CountTime(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck CheckLap(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck CountHits(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck CheckFinish(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck Damage(guest::Guest& g, RaceProgress* progress, int32_t racer);
RaceCheck DrainSp(guest::Guest& g, RaceProgress* progress);
RaceCheck CheckItem(guest::Guest& g, RaceProgress* progress);
void Rank(guest::Guest& g, RaceProgress* progress);
void StartRoute(guest::Guest& g, RaceStates* states);
void RouteDistance(guest::Guest& g, RaceProgress* progress, int32_t course_route);

}  // namespace race_states

namespace race_states {

// RaceStates::Init (sub_821677B8)
void Init(guest::Guest& g, RaceStates* states);
// RaceMode::ModeAfterRace (sub_8214F490): the mode after a race (race_end.cpp).
void ModeAfterRace(guest::Guest& g, NextMode* answer);

// The race-end tally the money reward goes into.
struct RewardTally {
  guest::i32_be money;
  guest::u32_be unknown_4;
  guest::i32_be races;  // The entries counted, added to.
};
GUEST_SIZE(RewardTally, 12);

// RaceEnd::AddReward (sub_82105B60, probably; race_end.cpp): the reward for
// the race's entries of a side (`first_side` side 1) against `target` money,
// added to the tally's money and returned.
int32_t AddReward(RewardTally* tally, RaceEntries* entries, bool first_side, int32_t target);

}  // namespace race_states

namespace race_flow {

// RaceFlow::Init (sub_8215E9A8), in race_flow.cpp.
void Init(guest::Guest& g, RaceFlow* flow);

}  // namespace race_flow

// Time::Clamp (sub_820FF8E0, race_progress.cpp): 0 to 99:59.999.
uint32_t TimeClamp(uint32_t time);
void LoadingScreenFinish(guest::Guest& g, int32_t screen);
void LoadingScreenRun(guest::Guest& g, int32_t screen);
// race_loading.cpp: LoadingScreen::Show (sub_82245470: `show_tip` the tip
// (screen 0), the movie's frames or -1), UiMovie::SetFrames (sub_8228DF18: the
// movie's data at `movie`, its live scene's frames and its text's), the
// pending system request answered (sub_82290810: true when answered) and
// CourseSetup::Init (sub_8214FE68: `setup` the set-up's machine, its first).
void LoadingScreenShow(guest::Guest& g, uint32_t show_tip, uint32_t screen, int32_t frames);
void SetMovieFrames(uint32_t movie, uint32_t frames, uint32_t text_frames);
bool AnswerSystemRequest(guest::Guest& g);
void CourseSetupInit(guest::Guest& g, StateTable* setup);

}  // namespace game
