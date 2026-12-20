// The race HUD: the in-race screens' holder (RaceScreens at [0x826C7F98]),
// the race HUD in it (RaceHud), its gauges' curves and bars, the split
// screen's HUD (SplitHud) and the alternate HUD (AltHud). The race HUD
// machine that runs them is in race_hud_machine.h.

#pragma once

#include "game/guest_types.h"
#include "game/race_setup.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// RivalLogo is in game/game_modes.h; MenuList in game/race_screens.h.
struct MenuList;
struct RivalLogo;
struct Vehicle;

// A car's tachometer on a HUD (TachFaces, SplitTachFaces, AltTachFaces: a row
// by car id, game/table_refs.h).
struct TachFaces {
  u32_be curve;     // Which of the three curves.
  u32_be faces[3];  // The dial's picture by class.
};
GUEST_SIZE(TachFaces, 16);

// A gauge's response: up to 11 points (x, y), y linear between them.
struct HudCurve {
  struct Point {
    f32_be x;
    f32_be y;
  };
  static constexpr int kPoints = 11;

  Point points[kPoints];
  f32_be max_x;
  f32_be min_x;
  f32_be input;   // The last x evaluated (HudCurve::Eval).
  f32_be output;  // Its y; left as it was when x is out of range.
  uint8_t unknown_104[4];
  i32_be count;
};
GUEST_SIZE(HudCurve, 112);
GUEST_OFFSET(HudCurve, max_x, 88);
GUEST_OFFSET(HudCurve, output, 100);
GUEST_OFFSET(HudCurve, count, 108);

// A racer's bar: the value and a trail behind it move toward the target by
// at most their steps (HudBar::Step).
struct HudBar {
  f32_be value;
  f32_be value_step;
  f32_be trail;
  f32_be trail_step;
  f32_be min;
  f32_be max;
  f32_be target;
  u32_be rising;       // The value is at or above the trail and going up.
  u32_be low_playing;  // The low warning's animation has been played.
  u32_be trail_shown;  // Cleared when the trail meets the value.
};
GUEST_SIZE(HudBar, 40);
GUEST_OFFSET(HudBar, target, 24);
GUEST_OFFSET(HudBar, trail_shown, 36);

// The race HUD, at the screens holder's +16. Its movies are found by id in
// the movie table at RaceHud::Init.
struct RaceHud {
  // mode: which racers' panel is set up, ticked and drawn.
  enum Mode : uint32_t {
    kRacersPanel = 0,  // The racers' bars (movie 10).
    kTimerPanel = 1,   // The race timer (movie 13).
    kSplitsPanel = 2,  // The time trial's splits (movie 12).
    kTwoBarsPanel = 3,
    kMode4 = 4,
  };
  // gauge_slots: what each extra gauge shows.
  enum Gauge : int32_t {
    kNoGauge = -1,
    kGaugeFloat = 0,
    kGaugeInt119 = 1,
    kGaugeInt149 = 2,
  };
  static constexpr int kBars = 4;
  static constexpr int kGaugeSlots = 3;

  // The HUD options from player 0's save data (SaveOptions' first words):
  // node 3 shown, node 1 shown, the extra gauges shown, the mirror shown.
  u32_be show_node3;
  u32_be show_node1;
  u32_be show_extra_gauges;
  u32_be show_mirror;
  u32_be player;
  HudCurve tach_curve;
  HudCurve boost_curve;
  HudBar bars[kBars];
  f32_be nitrous;  // The nitrous bar (node 35): the value, full and empty.
  f32_be nitrous_full;
  f32_be nitrous_empty;
  i32_be sign_zone;   // The expressway sign's zone, -1 none.
  u32_be sign_flags;  // The course's sign arrows' table (12 bytes a zone).
  u32_be signs_on;
  i32_be place_zone;  // The place name's zone, -1 none.
  u32_be view;        // The camera view.
  u32_be counting_down;
  ptr<Vehicle> vehicle;  // The player's.
  ptr<RaceEntry> entry;  // The race progress's entry.
  u32_be mode;
  i32_be racer_count;
  u32_be racers_running;  // The racers' movie runs, else it's only drawn.
  i32_be item;            // The item shown, -1 none.
  i32_be timer_place;     // The timer panel's place animation.
  u32_be warning;         // The wrong way warning is shown.
  u32_be mirror_shown;
  u32_be has_float_gauge;
  i32_be gauge_slots[kGaugeSlots];
  u32_be recording_full;  // The input recording's full notice is shown.
  LapRecord best_lap;     // The splits panel's: the course record's best, or cleared.
  u32_be split_lap;       // The lap the splits were last shown for.
  i32_be split_ticks;     // Ticks until the splits' second animation.
  u32_be split_behind;    // The last split was slower than the best.
  u32_be split_counting;
  u32_be mirror_texture;  // The dashboard's texture 56 swapped out, 0 none.
  u32_be mirror_target;   // The mirror's render target and its size.
  u32_be mirror_width;
  u32_be mirror_height;
  u32_be racers_movie;     // Movie 10.
  u32_be dashboard_movie;  // Movie 0.
  u32_be countdown_movie;  // Movie 11.
  u32_be warning_movie;    // Movie 3.
  u32_be movie_620;        // Movie 2.
  u32_be timer_movie;      // Movie 13.
  u32_be intro_movie;      // Movie 1.
  u32_be splits_movie;     // Movie 12.
  u32_be movie_636;        // Movie 19.
};
GUEST_SIZE(RaceHud, 640);
GUEST_OFFSET(RaceHud, player, 16);
GUEST_OFFSET(RaceHud, tach_curve, 20);
GUEST_OFFSET(RaceHud, boost_curve, 132);
GUEST_OFFSET(RaceHud, bars, 244);
GUEST_OFFSET(RaceHud, nitrous, 404);
GUEST_OFFSET(RaceHud, sign_zone, 416);
GUEST_OFFSET(RaceHud, place_zone, 428);
GUEST_OFFSET(RaceHud, view, 432);
GUEST_OFFSET(RaceHud, counting_down, 436);
GUEST_OFFSET(RaceHud, vehicle, 440);
GUEST_OFFSET(RaceHud, entry, 444);
GUEST_OFFSET(RaceHud, mode, 448);
GUEST_OFFSET(RaceHud, item, 460);
GUEST_OFFSET(RaceHud, warning, 468);
GUEST_OFFSET(RaceHud, mirror_shown, 472);
GUEST_OFFSET(RaceHud, gauge_slots, 480);
GUEST_OFFSET(RaceHud, recording_full, 492);
GUEST_OFFSET(RaceHud, best_lap, 496);
GUEST_OFFSET(RaceHud, split_lap, 572);
GUEST_OFFSET(RaceHud, split_counting, 584);
GUEST_OFFSET(RaceHud, mirror_texture, 588);
GUEST_OFFSET(RaceHud, mirror_target, 592);
GUEST_OFFSET(RaceHud, racers_movie, 604);
GUEST_OFFSET(RaceHud, dashboard_movie, 608);
GUEST_OFFSET(RaceHud, timer_movie, 624);
GUEST_OFFSET(RaceHud, movie_636, 636);

// The split screen's HUD at the holder's +656 (play mode 4): two players'
// dashboards and bars on movie 15, the countdown on movie 16.
struct SplitHudPlayer {
  HudCurve tach_curve;
  f32_be nitrous;  // The nitrous bar: the value, full and empty.
  f32_be nitrous_full;
  f32_be nitrous_empty;
};
GUEST_SIZE(SplitHudPlayer, 124);

struct SplitHud {
  enum Mode : uint32_t {
    kBars = 0,
    kTimer = 1,
  };

  SplitHudPlayer players[2];
  HudBar bars[2];
  i32_be places[2];
  u32_be counting_down;  // The countdown movie still runs.
  u32_be mode;
  ptr<RaceEntry> entry;
};
GUEST_SIZE(SplitHud, 348);
GUEST_OFFSET(SplitHud, bars, 248);
GUEST_OFFSET(SplitHud, places, 328);
GUEST_OFFSET(SplitHud, counting_down, 336);
GUEST_OFFSET(SplitHud, entry, 344);

// The alternate HUD (movie 22), shown in play mode 5 and in replays.
struct AltHud {
  u32_be shown;  // Toggled by its menu list's X button.
  HudCurve tach_curve;
  HudCurve boost_curve;
  f32_be nitrous;  // The nitrous bar (node 30): the value, full and empty.
  f32_be nitrous_full;
  f32_be nitrous_empty;
  ptr<Vehicle> vehicle;
  i32_be gauge_slots[3];  // RaceHud::Gauge
  u32_be view;  // 1: the big speed alone (AltHud::ToggleView).
  i32_be player;
};
GUEST_SIZE(AltHud, 264);
GUEST_OFFSET(AltHud, tach_curve, 4);
GUEST_OFFSET(AltHud, boost_curve, 116);
GUEST_OFFSET(AltHud, nitrous, 228);
GUEST_OFFSET(AltHud, vehicle, 240);
GUEST_OFFSET(AltHud, gauge_slots, 244);
GUEST_OFFSET(AltHud, view, 256);

// The alternate HUD and its menu list, at the holder's +1004.
struct AltHudSlot {
  ptr<AltHud> hud;
  ptr<MenuList> menu;
};
GUEST_SIZE(AltHudSlot, 8);

// The in-race screens' holder (1,040 bytes, VirtualAlloc'd) at [0x826C7F98].
struct RaceScreens {
  static constexpr uint32_t kReplayHud = 0x1;  // flags: the replay's HUD (the alternate one).

  uint8_t unknown_0[8];
  u32_be flags;
  uint8_t unknown_12[4];
  RaceHud hud;
  SplitHud split_hud;
  AltHudSlot alt_hud;
  u32_be pause_menu;         // [0x826C7F78]
  u32_be split_pause_menu;   // [0x826C7F88]
  u32_be after_race_menu;    // [0x826C7FB0]
  u32_be career_results;     // [0x826C7FA8]
  u32_be race_results;       // [0x8280DE28]
  u32_be split_results;      // [0x8280DE2C]
  u32_be system_link_menu;   // [0x8280DE20]
};
GUEST_SIZE(RaceScreens, 1040);
GUEST_OFFSET(RaceScreens, flags, 8);
GUEST_OFFSET(RaceScreens, hud, 16);
GUEST_OFFSET(RaceScreens, split_hud, 656);
GUEST_OFFSET(RaceScreens, alt_hud, 1004);
GUEST_OFFSET(RaceScreens, pause_menu, 1012);
GUEST_OFFSET(RaceScreens, after_race_menu, 1020);
GUEST_OFFSET(RaceScreens, system_link_menu, 1036);
constexpr uint32_t kRaceScreens = 0x826C7F98;  // Holds the holder's address.

// --- The race HUD (race_hud_object.cpp)

// HudCurve::Eval (sub_8220FEA0)
void HudCurveEval(HudCurve* curve, float x);
// HudBar::Step and Snap (sub_8220FD40, sub_8220FE88)
void HudBarStep(HudBar* bar, int32_t target);
void HudBarSnap(HudBar* bar);
// PowInt (sub_822119A8): x to the integer power n, in doubles.
double PowInt(double x, int32_t n);
// RaceHud::Touching (sub_82213608): the player's car has a wall contact.
bool RaceHudTouching(guest::Guest& g, uint32_t player);

void RaceHudInit(guest::Guest& g, RaceHud* hud);                // sub_82212FB8
void RaceHudReset(RaceHud* hud);                                // sub_8220FF48
void RaceHudSetPlayer(guest::Guest& g, RaceHud* hud, uint32_t player);  // sub_82210418
void RaceHudClearWarning(RaceHud* hud);                         // sub_82210028
void RaceHudSetUpGauges(guest::Guest& g, RaceHud* hud);         // sub_822119F8
void RaceHudResetNitrous(RaceHud* hud);                         // sub_822103F0
void RaceHudSetUpExtraGauges(RaceHud* hud);                     // sub_82211B18
void RaceHudSetUpMirror(guest::Guest& g, RaceHud* hud);         // sub_82211318
void RaceHudApplyOptions(RaceHud* hud);                         // sub_822104F0
void RaceHudSetUpSigns(guest::Guest& g, RaceHud* hud);          // sub_82210038
void RaceHudTearDown(guest::Guest& g, RaceHud* hud);            // sub_82211F08
void RaceHudSetMode(guest::Guest& g, RaceHud* hud, uint32_t mode);  // sub_822134F0
void RaceHudStartCountdown(guest::Guest& g, RaceHud* hud);      // sub_8220FFF8
void RaceHudStopCountdown(guest::Guest& g, RaceHud* hud);       // sub_82210610
void RaceHudTick(guest::Guest& g, RaceHud* hud, uint32_t flag);  // sub_822130F8
void RaceHudTickPanel(guest::Guest& g, RaceHud* hud);           // sub_822131D0
void RaceHudUpdateView(RaceHud* hud);                           // sub_822108F0
void RaceHudUpdateWarning(guest::Guest& g, RaceHud* hud);       // sub_822109D8
void RaceHudUpdateItem(guest::Guest& g, RaceHud* hud);          // sub_82211FA0
void RaceHudDraw(guest::Guest& g, RaceHud* hud);                // sub_82210630
void RaceHudRunWarning(guest::Guest& g, RaceHud* hud);          // sub_822107D0
void RaceHudDrawWarning(guest::Guest& g, RaceHud* hud);         // sub_82210850
void RaceHudRunItem(guest::Guest& g, RaceHud* hud);             // sub_82210890
void RaceHudRunCountdown(guest::Guest& g, RaceHud* hud);        // sub_822107C0
void RaceHudStartIntro(guest::Guest& g, RaceHud* hud);          // sub_822104A0
void RaceHudFinishIntro(guest::Guest& g, RaceHud* hud);         // sub_82210600
void RaceHudRunIntro(guest::Guest& g, RaceHud* hud);            // sub_82210880
void RaceHudStartMovie2(guest::Guest& g, RaceHud* hud);         // sub_82210450
void RaceHudFinishMovie2(guest::Guest& g, RaceHud* hud);        // sub_822105F0
void RaceHudRunMovie2(guest::Guest& g, RaceHud* hud);           // sub_82210870

// --- The race state these files read without race_states.h (race_hud.cpp)

uint32_t HudProgressItem();     // RaceProgress::item
float HudProgressLength();      // RaceProgress::length
uint32_t HudCameraView();       // Viewport 0's mode
uint32_t HudTimeAdd(guest::Guest& g, uint32_t a, uint32_t b);
uint32_t HudTimeSub(guest::Guest& g, uint32_t a, uint32_t b);

// --- The split screen's HUD (race_hud_object.cpp)

void SplitHudReset(SplitHud* hud);                                   // sub_82213658
void SplitHudSetUpGauges(guest::Guest& g, SplitHud* hud, int32_t player, RacerRecord* record);  // sub_822136D0
void SplitHudResetNitrous(SplitHud* hud, int32_t player, int32_t full);  // sub_82213530
void SplitHudSetMode(guest::Guest& g, SplitHud* hud, uint32_t mode);  // sub_822145F8
void SplitHudFinish(SplitHud* hud);                                  // sub_82214618
void SplitHudStartCountdown(guest::Guest& g, SplitHud* hud);         // sub_822137D8
void SplitHudStopCountdown(guest::Guest& g, SplitHud* hud);          // sub_82213AF0
void SplitHudTick(guest::Guest& g, SplitHud* hud);                   // sub_82214638
void SplitHudTickPanel(guest::Guest& g, SplitHud* hud);              // sub_822147F8
void SplitHudRun(guest::Guest& g, uint32_t draw_only);               // sub_82213B40
void SplitHudRunCountdown(guest::Guest& g, SplitHud* hud, uint32_t draw_only);  // sub_82213B90

// --- The holder (race_hud_object.cpp)

void RaceScreensCreate(guest::Guest& g, uint32_t kind);  // sub_8220FCC8
void RaceScreensDestroy(guest::Guest& g);                // sub_8220FAA0

// --- The alternate HUD (race_hud_object.cpp)

void AltHudRunMovie(guest::Guest& g);                          // sub_82214918
void AltHudShowPanels(AltHudSlot* slot);                       // sub_82214A90
void AltHudSetUp(guest::Guest& g, AltHudSlot* slot, int32_t player);  // sub_82215968
void AltHudToggleView(guest::Guest& g, AltHudSlot* slot);      // sub_82215490
bool AltHudTick(guest::Guest& g, AltHudSlot* slot);            // sub_822157D0: false always
void AltHudDestroy(guest::Guest& g, AltHudSlot* slot);         // sub_822148C0
void MakeAltHud(guest::Guest& g, AltHudSlot* slot);            // sub_82214818

// --- Wrapped by subtick (race_hud.cpp)

// RaceHud::UpdateCountdown (sub_82210730) and RivalLogo::Draw (sub_8220F7B0).
void RaceHudUpdateCountdown(guest::Guest& g, RaceHud* hud);
void RivalLogoDraw(guest::Guest& g, RivalLogo* logo);

}  // namespace game
