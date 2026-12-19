// The race HUD machine and the HUD's movie runs (--native_race_hud, the flag
// for race_hud_object.cpp too): the machine's set-up (its transitions), its
// handlers by state and play mode, the prize money after a career race,
// RaceHud::RunMovie and RivalLogo::Draw. The other in-race screens (the
// pause menus, results, the menu after the race) stay recompiled.
// RivalLogo::Draw is hooked by subtick (subtick/per_frame_logic.cpp), which
// calls ours below.

#include "game/race_hud_machine.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/data_tables.h"
#include "game/front_end_movies.h"
#include "game/race_camera.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/vehicle.h"
#include "hooks/native_calls.h"

#include <cmath>
#include <iterator>
#include <climits>

SBX_SETTING_BOOL(native_race_hud, true, "Overrides", "Menus", "Race HUD, its machine, the minimap's and sprites' helpers.");

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

constexpr uint32_t kMovieTable = 0x826B59AC;
constexpr uint32_t kLinkResults = 0x8280FE38;  // [it]

struct LinkResults {
  uint8_t unknown_0[236];
  u32_be retry;  // Set when the pause menu's answer 9 comes in race mode 7.
};
GUEST_OFFSET(LinkResults, retry, 236);

// Read-only image data.
constexpr float kWinStreakBonus[6] = {2.0f, 1.7f, 1.5f, 1.3f, 1.2f, 1.1f};  // 0x820021A8...
constexpr int16_t kWinStreaks[6] = {20, 15, 10, 7, 5, 3};
constexpr float kPenaltySign = -1.0f;  // 0x82001BD8
constexpr int32_t kMaxMoney = 9999999;

// Machine states (only those the handlers set).
constexpr uint32_t kStateRace = 7;
constexpr uint32_t kStateResults = 22;

// Messages the handlers post.
constexpr uint32_t kPostLeftPause = 29;
constexpr uint32_t kPostQuit = 20;
constexpr uint32_t kPostQuit2 = 21;
constexpr uint32_t kPostContinue = 40;
constexpr uint32_t kPostReplay = 42;
constexpr uint32_t kPostAbort = 45;
constexpr uint32_t kPostMenu = 48;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
RaceData* Race() { return At<RaceData>(Global(kRaceDataPointer)); }

using base::TruncateToInt32;

RaceHud* Hud(RaceHudMachine* m) { return &m->screens->hud; }
SplitHud* Split(RaceHudMachine* m) { return &m->screens->split_hud; }
bool ReplayHud(RaceHudMachine* m) { return (m->screens->flags & RaceScreens::kReplayHud) != 0; }

// The play modes (RaceData::play_mode) the race HUD runs in.
bool RaceHudMode(int32_t mode) { return (mode >= 1 && mode <= 3) || mode == 6; }

// RaceEntries::At(-1): the race progress's entry.
RaceEntry* CurrentEntry() { return RaceEntriesAt(&Race()->entries, -1); }
// Stages::Type (sub_820FFD38) of the current stage.
uint32_t StageType(Guest& g) { return g.Call(sub_820FFD38, &Race()->stages, -1); }

// RaceScreens::RunMovie18 (sub_82209790): the attract race's movie.
void RunMovie18(Guest& g, RaceHudMachine* m) { g.Call(sub_82209790, &m->screens->unknown_12); }

// The split screen's HUD (recompiled).
void SplitTick(Guest& g, RaceHudMachine* m) { SplitHudTick(g, Split(m)); }
void SplitDraw(Guest& g, RaceHudMachine*, uint32_t draw_only) { SplitHudRun(g, draw_only); }
void SplitDrawCountdown(Guest& g, RaceHudMachine* m, uint32_t draw_only) {
  SplitHudRunCountdown(g, Split(m), draw_only);
}
void SplitStopCountdown(Guest& g, RaceHudMachine* m) { SplitHudStopCountdown(g, Split(m)); }
void SplitTickPanel(Guest& g, RaceHudMachine* m) { SplitHudTickPanel(g, Split(m)); }

// The other in-race screens (recompiled).
void OpenPauseMenu(Guest& g, RaceHudMachine* m, uint32_t page, uint32_t mode) {
  g.Call(sub_8220D7C0, m->screens->pause_menu, page, mode);  // PauseMenu::Open
}
void OpenSplitPause(Guest& g, RaceHudMachine* m) {
  SplitPauseOpen(g, At<SplitPauseMenu>(m->screens->split_pause_menu), m->paused_30 != 0 ? 1u : 0u,
                 ReplayHud(m) ? 1u : 0u);
}
void DrawPauseMenu(Guest& g, RaceHudMachine* m) {
  g.Call(sub_8220D848, m->screens->pause_menu);  // PauseMenu::Draw
}
void DrawSplitPause(Guest& g, RaceHudMachine* m) {
  SplitPauseDraw(g, At<SplitPauseMenu>(m->screens->split_pause_menu));
}
void ShowAfterRaceMenu(Guest& g, RaceHudMachine* m, uint32_t page, uint32_t link) {
  g.Call(sub_82219710, m->screens->after_race_menu, page, link);  // AfterRaceMenu::Open
}
// sub_821611F0 does nothing; the game calls it on the screens it closes.
void Nothing(Guest& g, uint32_t screen) { g.Call(sub_821611F0, screen); }

// RaceTimer movie (sub_82210690): the timer's movie run.
void RunTimerMovie(Guest& g, RaceHud* hud, uint32_t draw_only) {
  g.Call(sub_8211E378, hud->timer_movie, draw_only);  // UiMovie::Run
}

}  // namespace

// RaceHud::RunMovie (sub_82211F50): the panel's movie by the HUD's mode;
// `draw_only` passed to UiMovie::Run.
void RaceHudRunMovie(Guest& g, RaceHud* hud, uint32_t draw_only) {
  switch (hud->mode) {
    case RaceHud::kRacersPanel:
      if (hud->racers_running != 0) {
        g.Call(sub_8211E378, hud->racers_movie, draw_only);  // UiMovie::Run
      } else {
        g.Call(sub_8211D440, hud->racers_movie);  // UiMovie::Draw
      }
      return;
    case RaceHud::kTimerPanel:
      RunTimerMovie(g, hud, draw_only);
      return;
    case RaceHud::kSplitsPanel:
    case RaceHud::kMode4:
      g.Call(sub_8211E378, hud->splits_movie, draw_only);  // UiMovie::Run
      return;
    case RaceHud::kTwoBarsPanel:  // sub_822106E0
      if (hud->racers_running != 0) {
        g.Call(sub_8211E378, hud->racers_movie, draw_only);  // UiMovie::Run
      } else {
        g.Call(sub_8211D440, hud->racers_movie);  // UiMovie::Draw
      }
      g.Call(sub_8211D440, hud->movie_636);  // UiMovie::Draw
      return;
    default:
      return;
  }
}

// --- The state the HUD reads without race_states.h (race_hud.h)

uint32_t HudProgressItem() { return At<RaceProgress>(Global(kRaceProgress))->item; }
float HudProgressLength() { return At<RaceProgress>(Global(kRaceProgress))->length; }
uint32_t HudCameraView() { return At<Viewports>(Global(kViewports))->players[0]->mode; }
uint32_t HudTimeAdd(Guest& g, uint32_t a, uint32_t b) { return race_states::TimeAdd(g, a, b); }
uint32_t HudTimeSub(Guest& g, uint32_t a, uint32_t b) { return race_states::TimeSub(g, a, b); }

// RaceHud::UpdateCountdown (sub_82210730): runs the countdown movie, keeps
// whether it still runs, and beeps on its animation's frames 60, 120 and 180
// (menu sound 8) and 240 (sound 9, the start).
void RaceHudUpdateCountdown(Guest& g, RaceHud* hud) {
  constexpr uint32_t kBeepSound = 8;
  constexpr uint32_t kStartSound = 9;
  hud->counting_down = g.Call(sub_8211E378, hud->countdown_movie, 0u);  // UiMovie::Run
  g.Call(sub_8211BBD0, hud->countdown_movie, -1, 0u);  // UiMovie::AnimationTime
  const double time = g.ctx.f1.f64;
  const int32_t frame = TruncateToInt32(time);
  if (frame == 60 || frame == 120 || frame == 180) {
    PlayMenuSound(g, kBeepSound);
  } else if (frame == 240) {
    PlayMenuSound(g, kStartSound);
  }
}

namespace {

// --- The handlers: m the machine, d the race mode's dispatcher.

// Before the start: the HUD ticked (or the split screen's).
void PreRaceUpdate(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  if (RaceHudMode(mode)) {
    RaceHudTick(g, Hud(m), 0);
    RaceHudUpdateView(Hud(m));
    RaceHudUpdateWarning(g, Hud(m));
    RaceHudUpdateItem(g, Hud(m));
  } else if (mode == 4) {
    SplitTick(g, m);
  }
}

void PreRaceDraw(Guest& g, RaceHudMachine* m) {
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (RaceHudMode(mode)) {
    RaceHudDraw(g, Hud(m));
    RaceHudRunWarning(g, Hud(m));
    RaceHudRunItem(g, Hud(m));
  } else if (mode == 4) {
    SplitDraw(g, m, 0);
  }
}

void CountdownDraw(Guest& g, RaceHudMachine* m) {
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (RaceHudMode(mode)) {
    RaceHud* hud = Hud(m);
    RaceHudDraw(g, hud);
    RaceHudRunMovie(g, hud, 0);
    g.Call(sub_82210730, hud);  // RaceHud::UpdateCountdown (subtick's wrapper)
    RaceHudRunWarning(g, hud);
  } else if (mode == 4) {
    SplitDraw(g, m, 0);
    SplitDrawCountdown(g, m, 0);
  } else if (mode == 5) {
    AltHudRunMovie(g);
  }
}

void StopCountdown(Guest& g, RaceHudMachine* m) {
  RaceHudStartMovie2(g, Hud(m));
  const int32_t mode = m->play_mode;
  if (RaceHudMode(mode)) {
    RaceHudStopCountdown(g, Hud(m));
  } else if (mode == 4) {
    SplitStopCountdown(g, m);
  }
}

void Movie2Draw(Guest& g, RaceHudMachine* m) {
  RaceHudDraw(g, Hud(m));
  RaceHudRunMovie2(g, Hud(m));
}

void Movie2Update(Guest& g, RaceHudMachine* m) {
  RaceHudTick(g, Hud(m), 0);
  RaceHudUpdateView(Hud(m));
}

void IntroUpdate(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  if (RaceHudMode(mode)) {
    RaceHudTick(g, Hud(m), 0);
    RaceHudUpdateView(Hud(m));
    RaceHudUpdateWarning(g, Hud(m));
  } else if (mode == 4) {
    SplitTick(g, m);
  }
}

void IntroDraw(Guest& g, RaceHudMachine* m) {
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (RaceHudMode(mode)) {
    RaceHudRunIntro(g, Hud(m));
    RaceHudDraw(g, Hud(m));
    RaceHudRunWarning(g, Hud(m));
  } else if (mode == 4) {
    SplitDraw(g, m, 0);
  }
}

// The pause menu closed: the HUD options applied again.
void ClosePause(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  if (RaceHudMode(mode)) {
    g.Call(sub_8220B5C8, m->screens->pause_menu);  // PauseMenu::Close
    RaceHudApplyOptions(Hud(m));
  } else if (mode == 4) {
    Nothing(g, m->screens->split_pause_menu);
  }
  m->paused_30 = 0;
}

void AfterRaceDraw(Guest& g, RaceHudMachine* m) {
  RaceEntry* entry = CurrentEntry();
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (mode >= 1 && mode <= 4) {
    if (mode == 4) {
      SplitDraw(g, m, 0);
    } else {
      RaceHudDraw(g, Hud(m));
    }
    g.Call(sub_822197F0, m->screens->after_race_menu);  // AfterRaceMenu::Draw
  } else if (mode == 6 && (entry->wall_mode == 1 || entry->wall_mode == 3)) {
    g.Call(sub_8221CAE8, m->screens->system_link_menu);
  }
}

// The pause menu at its page for the stage's type.
void OpenPauseByStage(Guest& g, RaceHudMachine* m) {
  uint32_t page = 0;
  switch (StageType(g)) {
    case 0:
    case 2:
      page = 7;
      break;
    case 1:
    case 3:
      page = 6;
      break;
    default:
      break;
  }
  OpenPauseMenu(g, m, page, 0);
}

// RaceHudMachine::IsFirstDay (sub_8216B298): a career race on day 1.
bool IsFirstDay() {
  if (Race()->play_mode != RaceData::kPlayCareer) {
    return false;
  }
  const int32_t day = SaveDataOf(0)->day;
  return day <= 999 && day == 1;
}

// RaceHudMachine::OpponentPrize (sub_8216A6B8): an opponent's prize money by
// its kind and how often it was beaten.
int32_t OpponentPrize(int32_t item) {
  if (item == -1) {
    return 0;
  }
  const ItemRecord* record = DataItem(item);
  const ItemResult& result = SaveDataOf(0)->item_results[item];
  const int32_t rank = record->sort_key + 1;
  int32_t beaten = 1;
  if (uint16_t(result.wins) == 1) {
    beaten = (result.unknown_0 == 0 && uint16_t(result.unknown_4) == 0) ? 3 : 2;
  }
  int32_t base = 0;
  switch (uint32_t(int32_t(record->kind))) {
    case 0:
      base = 10;
      break;
    case 1:
      base = 20;
      break;
    case 2:
      base = 15;
      break;
    case 3:
    case 4:
    case 5:
      base = 30;
      break;
    default:
      break;
  }
  return base / 10 * beaten * rank * 10000 / 1000;
}

// RaceHudMachine::ItemBonus (sub_8216A7D0): items 376 to 399 beaten once pay
// a bonus.
int32_t ItemBonus(int32_t item) {
  if (item == -1) {
    return 0;
  }
  if (uint16_t(SaveDataOf(0)->item_results[item].wins) != 1) {
    return 0;
  }
  const uint32_t index = uint32_t(item - 376);
  int32_t bonus = 0;
  if (index <= 2) {
    bonus = 1000000;
  } else if (index <= 5) {
    bonus = 1500000;
  } else if (index == 6) {
    bonus = 2000000;
  } else if (index <= 14) {
    bonus = 3000000;
  } else if (index == 15) {
    bonus = 5000000;
  } else if (index <= 22) {
    bonus = 10000000;
  } else if (index == 23) {
    bonus = 100000000;
  }
  return bonus / 1000;
}

// The screens holder made for the play mode and the stage.
void CreateScreens(Guest& g, RaceHudMachine* m) {
  RaceData* race = Race();
  m->play_mode = race->play_mode;
  const uint32_t type = StageType(g);
  int32_t kind = -1;
  switch (uint32_t(m->play_mode)) {
    case 0:
      kind = 8;
      break;
    case 1:
      if (type == 0 || type == 2 || type == 4) {
        kind = 0;
      } else if (type == 1 || type == 3) {
        kind = race->race_mode != 0 ? 1 : 2;
      }
      break;
    case 2:
      kind = 2;
      break;
    case 3:
      kind = 3;
      break;
    case 4:
      if (type == 0 || type == 2) {
        kind = 4;
      } else if (type == 1 || type == 3) {
        kind = 5;
      }
      break;
    case 5:
      kind = 9;
      break;
    case 6:
      if (type == 0 || type == 2) {
        kind = 7;
      } else if (type == 1 || type == 3) {
        kind = 6;
      }
      break;
    default:
      kind = 10;
      break;
  }
  if (kind != -1) {
    RaceScreensCreate(g, uint32_t(kind));
  }
  m->screens.address = Global(kRaceScreens);
}

// The countdown: when it's done the race state.
void CountdownUpdate(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  int32_t still = 0;
  if (RaceHudMode(mode)) {
    RaceHud* hud = Hud(m);
    RaceHudTick(g, hud, 1);
    RaceHudUpdateWarning(g, hud);
    RaceHudTickPanel(g, hud);
    RaceHudUpdateView(hud);
    still = int32_t(Hud(m)->counting_down);
  } else if (mode == 4) {
    SplitTick(g, m);
    SplitTickPanel(g, m);
    still = int32_t(Split(m)->counting_down);
  } else if (mode != 5) {
    return;
  }
  if (still == 0) {
    m->machine.state = kStateRace;
  }
}

// The countdown starts: the panel picked by play mode and stage type.
void StartCountdown(Guest& g, RaceHudMachine* m) {
  const uint32_t mode = m->play_mode;
  uint32_t panel = 0;
  if (mode == 1) {
    const uint32_t type = StageType(g);
    if (type == 1 || type == 3) {
      panel = Race()->race_mode == 0 ? 2 : 1;
    }
  } else if (mode == 2) {
    panel = 2;
  } else if (mode == 4) {
    const uint32_t type = StageType(g);
    if (type == 1 || type == 3) {
      panel = 1;
    }
  } else if (mode == 6) {
    const uint32_t type = StageType(g);
    if (type == 0 || type == 2) {
      panel = 3;
    } else if (type == 1 || type == 3) {
      panel = 4;
    }
  }
  if (ReplayHud(m)) {
    return;
  }
  RaceEntry* entry = &At<RaceProgress>(Global(kRaceProgress))->entry;
  if (RaceHudMode(int32_t(mode))) {
    m->screens->hud.entry = entry;
    RaceHudSetMode(g, Hud(m), panel);
    RaceHudStartCountdown(g, Hud(m));
  } else if (mode == 4) {
    m->screens->split_hud.entry = entry;
    SplitHudSetMode(g, Split(m), panel);
    SplitHudStartCountdown(g, Split(m));
  }
}

void RaceDraw(Guest& g, RaceHudMachine* m) {
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (RaceHudMode(mode)) {
    if (ReplayHud(m)) {
      AltHudRunMovie(g);
      return;
    }
    RaceHudDraw(g, Hud(m));
    RaceHudRunWarning(g, Hud(m));
    RaceHudRunMovie(g, Hud(m), 0);
  } else if (mode == 4) {
    if (ReplayHud(m)) {
      AltHudRunMovie(g);
      return;
    }
    SplitDraw(g, m, 0);
  } else if (mode == 5) {
    AltHudRunMovie(g);
  }
}

// Message 58: the alternate HUD's view toggled where it's shown.
void ToggleView(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  if (mode <= 0 || mode > 6) {
    return;
  }
  if (mode == 5 || ReplayHud(m)) {
    AltHudToggleView(g, &m->screens->alt_hud);
  }
}

// The pause menus' draws: `run` 1 runs the panel's movie (draw only), and
// with `countdown` the countdown's movie too.
void PauseDraw(Guest& g, RaceHudMachine* m, bool run, bool countdown) {
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
    return;
  }
  if (RaceHudMode(mode) || (mode == 5 && !countdown)) {
    if (mode == 5 || ReplayHud(m)) {
      if (countdown) {
        return;
      }
      DrawPauseMenu(g, m);
      AltHudRunMovie(g);
      return;
    }
    RaceHudDraw(g, Hud(m));
    if (run) {
      RaceHudRunMovie(g, Hud(m), 1);
    }
    if (countdown) {
      RaceHudRunCountdown(g, Hud(m));
    }
    RaceHudDrawWarning(g, Hud(m));
    DrawPauseMenu(g, m);
    return;
  }
  if (mode != 4) {
    return;
  }
  if (countdown) {
    SplitDraw(g, m, 1);
    SplitDrawCountdown(g, m, 1);
    DrawSplitPause(g, m);
    return;
  }
  if (ReplayHud(m)) {
    DrawSplitPause(g, m);
    AltHudRunMovie(g);
    return;
  }
  SplitDraw(g, m, 1);
  DrawSplitPause(g, m);
}

// The results closed: each screen of the play mode, then the menu after the race.
void CloseResults(Guest& g, RaceHudMachine* m) {
  RaceData* race = Race();
  RaceScreens* screens = m->screens;
  switch (int32_t(race->play_mode)) {
    case 1:
      if (race->race_mode != 0) {
        Nothing(g, screens->career_results);
      } else {
        Nothing(g, screens->race_results);
      }
      break;
    case 2:
      Nothing(g, screens->race_results);
      break;
    case 4:
      Nothing(g, screens->split_results);
      break;
    case 6:
      Nothing(g, m->screens->split_results);
      g.Call(sub_82219EC8, m->screens->system_link_menu);
      break;
    default:
      break;
  }
  g.Call(sub_82218140, m->screens->after_race_menu);  // AfterRaceMenu::Close
  m->screens->hud.signs_on = 1;
}

// The race's results (play modes 1 and 2), then the menu after the race at
// page 4 (`career`) or 5.
void ShowResults(Guest& g, RaceHudMachine* m, uint32_t career) {
  RaceEntry* entry = CurrentEntry();
  if (!ReplayHud(m)) {
    guest::StackFrame frame(g.ctx, 144);
    RaceResultsRecord* record = At<RaceResultsRecord>(frame.Local(80));
    record->time = entry->parts[0].time;
    record->course = *reinterpret_cast<u32_be*>(entry->unknown_3892);
    record->shown = 1;
    record->car_id = Race()->racers.records[0].car.car_id;
    record->place = uint32_t(int32_t(At<RaceProgress>(Global(kRaceProgress))->entry.parts[0].place));
    g.Call(sub_8221D518, m->screens->race_results, record);  // RaceResults::Show
  }
  ShowAfterRaceMenu(g, m, career != 0 ? 4 : 5, entry->unknown_3920 == 3 ? 1 : 0);
}

// The split screen's results.
void ShowSplitResults(Guest& g, RaceHudMachine* m) {
  RaceEntry* entry = CurrentEntry();
  if (!ReplayHud(m)) {
    SplitHudFinish(Split(m));
    uint32_t winner = 0;
    switch (int32_t(entry->unknown_3924)) {
      case 1:
        winner = 0;
        AltHudSetUp(g, &m->screens->alt_hud, 0);
        break;
      case 2:
        winner = 1;
        AltHudSetUp(g, &m->screens->alt_hud, 1);
        break;
      case 3:
        winner = 2;
        AltHudSetUp(g, &m->screens->alt_hud, 0);
        break;
      default:
        break;
    }
    g.Call(sub_8221DBA0, m->screens->split_results, winner, 0u);  // SplitResults::Show
  }
  ShowAfterRaceMenu(g, m, 6, entry->unknown_3920 == 3 ? 1 : 0);
}

// The first player's racer record's flag word (Car::unknown_3888).
uint32_t PlayerCarFlags() {
  RaceRacers* racers = At<RaceRacers>(Global(kRaceRacers));
  return Race()->racers.records[racers->racers[0]->record].car.unknown_3888;
}

// The machine's set-up once the race has loaded: the HUD for the play mode.
void SetUp(Guest& g, RaceHudMachine* m) {
  const int32_t mode = m->play_mode;
  RaceScreens* screens = m->screens;
  RaceHud* hud = &screens->hud;
  bool hud_set_up = false;
  if (mode == 1 || mode == 2) {
    AltHudSetUp(g, &screens->alt_hud, 0);
    RaceHudSetPlayer(g, hud, 0);
    hud_set_up = true;
  } else if (mode == 3) {
    RaceHudSetPlayer(g, hud, 0);
    hud_set_up = true;
  } else if (mode == 4) {
    SplitHud* split = &screens->split_hud;
    for (int32_t i = 0; i < 2; i++) {
      RacerRecord* record = &Race()->racers.records[i];
      Vehicle* vehicle = VehicleGet(uint32_t(i));
      SplitHudReset(split);
      SplitHudSetUpGauges(g, split, i, record);
      SplitHudResetNitrous(split, i, TruncateToInt32(vehicle->dynamics.nitrous_left));
    }
    AltHudSetUp(g, &screens->alt_hud, 0);
  } else if (mode == 5) {
    AltHudSetUp(g, &screens->alt_hud, 0);
  } else if (mode == 6) {
    const int32_t player = (PlayerCarFlags() & 0x400) != 0 ? 1 : 0;
    RaceHudSetPlayer(g, hud, uint32_t(player));
    AltHudSetUp(g, &screens->alt_hud, player);
    hud_set_up = true;
  }
  if (hud_set_up) {
    RaceHudReset(hud);
    RaceHudClearWarning(hud);
    RaceHudSetUpGauges(g, hud);
    RaceHudResetNitrous(hud);
    RaceHudSetUpExtraGauges(hud);
    RaceHudSetUpMirror(g, hud);
    RaceHudApplyOptions(hud);
    RaceHudSetUpSigns(g, hud);
  }
  m->paused_30 = 0;
}

// The pause menu opened by the play mode (message 29 before the race).
void OpenPause(Guest& g, RaceHudMachine* m) {
  switch (int32_t(m->play_mode)) {
    case 1:
      OpenPauseMenu(g, m, ReplayHud(m) ? 8 : 0, 0);
      break;
    case 2:
      OpenPauseMenu(g, m, 3, 0);
      break;
    case 3:
      OpenPauseMenu(g, m, 4, 0);
      break;
    case 4:
      OpenSplitPause(g, m);
      break;
    case 5:
      OpenPauseMenu(g, m, 8, 0);
      break;
    case 6:
      OpenPauseByStage(g, m);
      break;
    default:
      break;
  }
}

void ResultsDraw(Guest& g, RaceHudMachine* m) {
  RaceData* race = Race();
  const uint32_t mode = race->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (mode == 1 && race->race_mode != 0) {
    if (!IsFirstDay()) {
      g.Call(sub_82217FA0, m->screens->career_results);  // CareerResults::Draw
    }
  } else if (mode == 1 || mode == 2) {
    g.Call(sub_8221D358, m->screens->race_results);  // RaceResults::Draw
  } else if (mode == 4 || mode == 6) {
    g.Call(sub_8221DC30, m->screens->split_results);  // SplitResults::Draw
  }
  if (m->play_mode == 4) {
    SplitDraw(g, m, 0);
  } else {
    RaceHudDraw(g, Hud(m));
  }
}

// The system link's results (play mode 6). The original's 144-byte frame
// is held throughout, so the menu's record holds what the stack held.
void ShowLinkResults(Guest& g, RaceHudMachine* m) {
  guest::StackFrame frame(g.ctx, 144);
  RaceEntry* entry = CurrentEntry();
  const uint32_t stage_type = entry->wall_mode;
  if (!ReplayHud(m)) {
    uint32_t winner = 0;
    uint32_t kind = 1;
    if (stage_type == 1 || stage_type == 3) {
      winner = 0;
      kind = 2;
    } else if (stage_type == 0 || stage_type == 2) {
      const bool second = (PlayerCarFlags() & 0x400) != 0;
      switch (int32_t(entry->unknown_3924)) {
        case 1:
          winner = second ? 1 : 0;
          break;
        case 2:
          winner = second ? 0 : 1;
          break;
        case 3:
          winner = 2;
          break;
        default:
          break;
      }
    } else {
      kind = 0;
    }
    if (kind != 0) {
      g.Call(sub_8221DBA0, m->screens->split_results, winner, kind);  // SplitResults::Show
    }
  }
  if (stage_type == 1 || stage_type == 3) {
    // The menu copies 24 bytes; the original writes only +4 and +12 (the
    // others keep what the stack held).
    struct LinkRecord {
      u32_be unknown_0;
      u32_be time;
      u32_be unknown_8;
      u32_be unknown_12;
      u32_be unknown_16[2];
    };
    LinkRecord* record = At<LinkRecord>(frame.Local(80));
    record->time = entry->parts[0].time;
    record->unknown_12 = entry->parts[0].unknown_0;
    g.Call(sub_8221C7D0, m->screens->system_link_menu, record);
  }
}

// RaceHudMachine::OpenCareerPause (sub_8216B770)
void OpenCareerPause(Guest& g, RaceHudMachine* m) { OpenPauseMenu(g, m, 1, IsFirstDay() ? 1 : 0); }

// The race: the HUD ticked by play mode; the alternate HUD's tick may quit.
void RaceUpdate(Guest& g, RaceHudMachine* m, MessageDispatcher* d) {
  const int32_t mode = m->play_mode;
  bool alt = false;
  if (RaceHudMode(mode)) {
    if (ReplayHud(m)) {
      alt = true;
    } else {
      RaceHud* hud = Hud(m);
      RaceHudTick(g, hud, 1);
      RaceHudUpdateView(hud);
      RaceHudUpdateWarning(g, hud);
      RaceHudTickPanel(g, hud);
    }
  } else if (mode == 5) {
    alt = true;
  } else if (mode == 4) {
    if (ReplayHud(m)) {
      alt = true;
    } else {
      SplitTick(g, m);
      SplitTickPanel(g, m);
    }
  }
  if (alt && AltHudTick(g, &m->screens->alt_hud)) {
    QueueMessage(d, kPostQuit);
  }
}

// The pause menu opened during the race.
void OpenRacePause(Guest& g, RaceHudMachine* m) {
  switch (int32_t(m->play_mode)) {
    case 1:
      if (ReplayHud(m)) {
        OpenPauseMenu(g, m, 8, 0);
      } else if (Race()->race_mode == 0) {
        OpenPauseMenu(g, m, 2, 0);
      } else {
        OpenCareerPause(g, m);
      }
      break;
    case 2:
      OpenPauseMenu(g, m, ReplayHud(m) ? 8 : 3, 0);
      break;
    case 3:
      OpenPauseMenu(g, m, 4, 0);
      break;
    case 4:
      OpenSplitPause(g, m);
      break;
    case 5:
      OpenPauseMenu(g, m, 8, 0);
      break;
    case 6:
      if (ReplayHud(m)) {
        OpenPauseMenu(g, m, 8, 0);
      } else {
        OpenPauseByStage(g, m);
      }
      break;
    default:
      break;
  }
}

// The pause menu's update and its answer.
void PauseUpdate(Guest& g, RaceHudMachine* m, MessageDispatcher* d) {
  const int32_t race_mode = Race()->race_mode;
  const int32_t mode = m->play_mode;
  uint32_t answer = 0;
  if (mode == 4) {
    answer = SplitPauseUpdate(g);
  } else if ((mode >= 1 && mode <= 3) || mode == 5 || mode == 6) {
    if (mode == 6 && race_mode == 8) {
      RaceHud* hud = Hud(m);
      RaceHudTick(g, hud, 1);
      RaceHudUpdateWarning(g, hud);
      RaceHudTickPanel(g, hud);
    }
    answer = g.Call(sub_8220D370, At<RaceScreens>(Global(kRaceScreens))->pause_menu);  // PauseMenu::Update
  }
  switch (answer) {
    case 1:
      QueueMessage(d, kPostLeftPause);
      break;
    case 2:
    case 6:
    case 7:
      QueueMessage(d, kPostMenu);
      break;
    case 3:
      QueueMessage(d, kPostAbort);
      RaceHudStopCountdown(g, &m->screens->hud);
      break;
    case 4:
      QueueMessage(d, kPostQuit);
      break;
    case 5:
      QueueMessage(d, kPostQuit2);
      break;
    case 8:
      RaceHudApplyOptions(&At<RaceScreens>(Global(kRaceScreens))->hud);
      break;
    case 9:
      QueueMessage(d, kPostMenu);
      if (race_mode == 7) {
        At<LinkResults>(Global(kLinkResults))->retry = 1;
      }
      break;
    default:
      break;
  }
}

// After the race: the menu's answer; play mode 6 by the system link's menu.
void AfterRaceUpdate(Guest& g, RaceHudMachine* m, MessageDispatcher* d) {
  const uint32_t stage_type = CurrentEntry()->wall_mode;
  const uint32_t mode = m->play_mode;
  if (mode == 0) {
    RunMovie18(g, m);
  } else if (RaceHudMode(mode)) {
    RaceHudTick(g, Hud(m), 0);
    RaceHudUpdateWarning(g, Hud(m));
  } else if (mode == 4) {
    SplitTick(g, m);
  }
  RaceScreens* screens = m->screens;
  auto replay_off = [&]() { m->screens->flags = m->screens->flags & ~RaceScreens::kReplayHud; };
  if (int32_t(mode) >= 1 && mode <= 4) {
    switch (g.Call(sub_822199C8, screens->after_race_menu)) {  // AfterRaceMenu::Update
      case 1:
      case 8:
        QueueMessage(d, kPostContinue);
        replay_off();
        break;
      case 2:
        QueueMessage(d, kPostReplay);
        m->screens->flags = m->screens->flags | RaceScreens::kReplayHud;
        break;
      case 4:
      case 5:
      case 7:
      case 9:
        QueueMessage(d, kPostMenu);
        replay_off();
        break;
      case 6:
        QueueMessage(d, kPostAbort);
        replay_off();
        break;
      default:
        break;
    }
    return;
  }
  if (mode != 6) {
    return;
  }
  if (stage_type == 0 || stage_type == 2) {
    QueueMessage(d, kPostContinue);
    return;
  }
  if (stage_type != 1 && stage_type != 3) {
    return;
  }
  switch (g.Call(sub_8221CD70, screens->system_link_menu)) {
    case 1:
      QueueMessage(d, kPostAbort);
      replay_off();
      break;
    case 2:
      QueueMessage(d, kPostReplay);
      m->screens->flags = m->screens->flags | RaceScreens::kReplayHud;
      break;
    case 3:
      QueueMessage(d, kPostMenu);
      replay_off();
      break;
    default:
      break;
  }
}

// The results' update; when they're done the results state (the first
// career day goes on to the menu).
void ResultsUpdate(Guest& g, RaceHudMachine* m, MessageDispatcher* d) {
  RaceData* race = Race();
  const uint32_t play_mode = race->play_mode;
  const uint32_t mode = m->play_mode;
  if (mode < 4 || mode == 6) {
    RaceHudTick(g, Hud(m), 0);
    RaceHudUpdateWarning(g, Hud(m));
  } else if (mode == 4) {
    SplitTick(g, m);
  }
  uint32_t done = 0;
  if (play_mode == 1 && race->race_mode != 0) {
    if (!IsFirstDay()) {
      done = g.Call(sub_82217D38, m->screens->career_results);  // CareerResults::Update
    }
  } else if (play_mode == 1 || play_mode == 2) {
    done = g.Call(sub_8221D4B8, m->screens->race_results);  // RaceResults::Update
  } else if (play_mode == 4 || play_mode == 6) {
    done = g.Call(sub_8221DB40, m->screens->split_results);  // SplitResults::Update
  }
  if (IsFirstDay()) {
    QueueMessage(d, kPostMenu);
    return;
  }
  if (done != 0 || ReplayHud(m)) {
    m->machine.state = kStateResults;
  }
}

// RaceHudMachine::AwardPrize (sub_8216BFF8): a career race's prize money
// (distance, opponents, items, the win streak's bonus, penalties) shown on
// the career results and added to player 0's money; then the menu after the
// race.
void AwardPrize(Guest& g, RaceHudMachine* m) {
  RaceEntry* entry = CurrentEntry();
  SaveData* save = m->play_mode == 1 ? SaveDataOf(0) : nullptr;
  if (!ReplayHud(m)) {
    struct Penalty {
      f32_be factor;
      i32_be money;
    };
    struct PrizeRecord {
      u32_be result;  // 0 won, 1 tie, 2 lost.
      i32_be opponents;
      i32_be distance;
      f32_be streak_bonus;
      i32_be with_bonus;
      i32_be items;
      f32_be penalty_factor;
      i32_be penalty;
      Penalty penalties[16];
      u32_be penalty_count;
      u32_be money;
    };
    static_assert(sizeof(PrizeRecord) == 168);
    struct Factors {
      u32_be unknown_0;
      f32_be factor;
    };
    guest::StackFrame frame(g.ctx, 336);
    PrizeRecord* prize = At<PrizeRecord>(frame.Local(96));
    g.Call(sub_8258C950, prize, 0u, 168u);  // memset
    if (entry->unknown_3920 == 1) {
      switch (int32_t(entry->unknown_3924)) {
        case 1:
          prize->result = 0;
          break;
        case 2:
          prize->result = 2;
          break;
        case 3:
          prize->result = 1;
          break;
        default:
          break;
      }
      if (entry->unknown_3924 == 1) {
        prize->distance = 0;
        prize->opponents = 0;
        prize->items = 0;
        prize->distance = TruncateToInt32(float(entry->parts[0].route_distance * 10.0f)) / 1000;
        for (int32_t i = 1; i < int32_t(entry->unknown_0); i++) {
          const int32_t racer = int32_t(entry->parts[i].unknown_4);
          prize->opponents = prize->opponents + OpponentPrize(racer);
          prize->items = prize->items + ItemBonus(racer);
        }
      }
    } else if (entry->unknown_3920 == 3) {
      prize->opponents = 0;
      prize->distance = 0;
      prize->result = 2;
    }
    float bonus = 0.0f;
    if (save != nullptr) {
      bonus = 1.0f;
      const uint32_t days = AddressOf(&save->stats.day_block);
      for (int i = 0; i < 6; i++) {
        if (int16_t(g.Call(sub_821104A8, days)) >= kWinStreaks[i]) {  // DayResults::WinStreak
          bonus = kWinStreakBonus[i];
          break;
        }
      }
    }
    prize->streak_bonus = bonus;
    prize->with_bonus = TruncateToInt32(float(prize->opponents + prize->distance) * bonus);
    const RaceEntryPart& part = entry->parts[0];
    const Factors* factors = reinterpret_cast<const Factors*>(part.unknown_836);
    float factor = 0.0f;
    if (part.unknown_964 != 0) {
      factor = factors[0].factor;
      if (factor == 0.0f) {
        factor = 1.0f;
      }
    }
    prize->penalty_factor = factor;
    prize->penalty = TruncateToInt32(factor * kPenaltySign);
    for (int32_t i = 1; i < int32_t(int16_t(part.unknown_964)); i++) {
      float each = factors[i].factor;
      if (each == 0.0f) {
        each = 1.0f;
      }
      const uint32_t n = prize->penalty_count;
      prize->penalty_count = n + 1;
      prize->penalties[n].factor = each;
      prize->penalties[n].money = TruncateToInt32(each * kPenaltySign);
    }
    SaveData* money_owner = reinterpret_cast<SaveData*>(guest::Host(AddressOf(save)));
    prize->money = money_owner->unknown_6116;
    g.Call(sub_82217E98, m->screens->career_results, prize);  // CareerResults::SetPrize
    int32_t total = prize->with_bonus + prize->penalty + prize->items;
    for (uint32_t i = 0; i < prize->penalty_count; i++) {
      total += prize->penalties[i].money;
    }
    g.Call(sub_821104B8, &money_owner->stats.day_block, total);  // DayResults::AddMoney
    int32_t money = int32_t(money_owner->unknown_6116) + total;
    if (money > kMaxMoney) {
      money = kMaxMoney;
    }
    money_owner->unknown_6116 = uint32_t(money);
    g.Call(sub_82110A88, &money_owner->stats, total);  // SaveStats::AddMoney
  }
  const uint32_t link = entry->unknown_3920 == 3 ? 1 : 0;
  RaceData* race = Race();
  uint32_t page;
  if (race->race_mode == 0) {
    page = 4;
  } else if (g.Call(sub_820FFB80, &race->stages) != 0 && entry->unknown_3924 == 1) {
    page = 3;
  } else {
    page = g.Call(sub_820FFDB8, &race->stages) != 0 ? 1 : 0;
  }
  ShowAfterRaceMenu(g, m, page, link);
}

// The race's end: its results by play mode.
void OnRaceEnd(Guest& g, RaceHudMachine* m) {
  guest::StackFrame frame(g.ctx, 96);  // As the original's (callees' frames as theirs).
  switch (int32_t(m->play_mode)) {
    case 1:
      if (Race()->race_mode == 0) {
        ShowResults(g, m, 1);
      } else if (!IsFirstDay()) {
        AwardPrize(g, m);
      }
      break;
    case 2:
      ShowResults(g, m, 0);
      break;
    case 4:
      ShowSplitResults(g, m);
      break;
    case 6:
      ShowLinkResults(g, m);
      break;
    default:
      break;
  }
  m->screens->hud.signs_on = 0;
}

void EndInCountdown(Guest& g, RaceHudMachine* m) {
  guest::StackFrame frame(g.ctx, 112);  // As the original's (callees' frames as theirs).
  const int32_t mode = m->play_mode;
  if (RaceHudMode(mode)) {
    RaceHudStopCountdown(g, Hud(m));
  } else if (mode == 4) {
    SplitStopCountdown(g, m);
  }
  OnRaceEnd(g, m);
}

// The machine's transitions (state, message, handler, next state).
constexpr Transition kTransitions[] = {
    {0, 0, 0x8216A8C0, 1},  {1, 0, Transition::kDoNothing, 0},
    {1, 4, 0x8216B2F8, 2},  {2, 0, 0x8216A0A8, 0},
    {2, 1, 0x8216A138, 0},  {2, 17, Transition::kNoHandler, 4},
    {2, 43, Transition::kNoHandler, 4},  {2, 5, 0x8216A3A8, 3},
    {2, 6, 0x8216A3A8, 3},  {2, 29, 0x8216B4A8, 9},
    {2, 30, 0x8216A4E0, 0},  {2, 49, Transition::kNoHandler, 24},
    {2, 19, 0x8216A308, 6},  {3, 0, 0x8216A3C8, 0},
    {3, 1, 0x8216A450, 0},  {3, 7, 0x8216A3B8, 2},
    {4, 26, 0x8216AB08, 5},  {4, 19, 0x8216A308, 6},
    {6, 0, 0x8216A358, 0},  {6, 1, 0x8216A318, 0},
    {6, 7, 0x8216A398, 2},  {5, 0, 0x8216AA40, 0},
    {5, 1, 0x8216A1C8, 0},  {5, 29, 0x8216B8E8, 11},
    {5, 30, 0x8216A4E0, 0},  {5, 38, 0x8216C510, 21},
    {5, 19, 0x8216A280, 6},  {7, 0, 0x8216B7C0, 0},
    {7, 1, 0x8216ACA8, 0},  {7, 29, 0x8216B8E8, 10},
    {7, 30, 0x8216A4E0, 0},  {7, 58, 0x8216AD60, 8},
    {7, 38, 0x8216C458, 21},  {7, 42, Transition::kNoHandler, 4},
    {7, 24, Transition::kNoHandler, 4},  {9, 0, 0x8216BA18, 0},
    {9, 1, 0x8216ADB0, 0},  {9, 29, 0x8216A4F0, 2},
    {9, 49, 0x8216A4F0, 24},  {9, 44, Transition::kNoHandler, 23},
    {8, 1, 0x8216A2F8, 0},  {8, 58, 0x8216AD60, 7},
    {10, 0, 0x8216BA18, 0},  {10, 1, 0x8216AE88, 0},
    {10, 29, 0x8216A4F0, 7},  {10, 44, Transition::kNoHandler, 23},
    {10, 49, 0x8216A4F0, 24},  {11, 0, 0x8216BA18, 0},
    {11, 1, 0x8216AF70, 0},  {11, 29, 0x8216A4F0, 5},
    {11, 49, 0x8216A4F0, 24},  {11, 44, Transition::kNoHandler, 23},
    {21, 0, 0x8216BE78, 0},  {21, 1, 0x8216B578, 0},
    {21, 49, 0x8216B040, 24},  {22, 0, 0x8216BC30, 0},
    {22, 1, 0x8216A570, 0},  {22, 7, 0x8216B040, 2},
    {22, 17, 0x8216B040, 4},  {22, 43, 0x8216B040, 4},
    {22, 44, 0x8216B040, 23},  {22, 49, 0x8216B040, 24},
    {23, 0, 0x8216AA30, 0},  {24, 0, Transition::kDoNothing, 0},
    {24, 50, 0x8216A0A0, 25},
};

}  // namespace

// Where the original builds each transition on its frame: the functor (its
// vtable, then the owner and function for a member call; the other words are
// whatever the frame held) and the handler it's copied into (6 words).
struct TransitionSlots {
  uint16_t functor;
  uint16_t handler;
};
constexpr TransitionSlots kTransitionSlots[] = {
    {1668, 2976}, {1028, 2016}, {196, 1920}, {1476, 2080}, {260, 3040}, {4100, 2144}, {4164, 3744},
    {1092, 2208}, {324, 3104}, {1796, 2272}, {388, 3552}, {4228, 2336}, {1156, 3168}, {452, 2400},
    {1540, 3872}, {516, 2464}, {1220, 3232}, {580, 2528}, {1732, 3616}, {644, 2592}, {1284, 3296},
    {708, 2656}, {1604, 3808}, {772, 2720}, {1348, 3360}, {836, 2784}, {1860, 3680}, {900, 2848},
    {1412, 3424}, {964, 2912}, {100, 3936}, {132, 1952}, {164, 1984}, {4068, 2048}, {4196, 2112},
    {228, 2176}, {292, 2240}, {356, 2304}, {420, 2368}, {4132, 2432}, {484, 2496}, {548, 2560},
    {612, 2624}, {676, 2688}, {740, 2752}, {4036, 2816}, {804, 2880}, {868, 2944}, {932, 3008},
    {996, 3072}, {1060, 3136}, {4004, 3200}, {1124, 3264}, {1188, 3328}, {1252, 3392},
    {1316, 3456}, {1380, 3520}, {1444, 3584}, {1508, 3648}, {1572, 3712}, {1636, 3776},
    {1700, 3840}, {1764, 3904}, {1828, 3968}, {1892, 3488},
};
static_assert(std::size(kTransitionSlots) == std::size(kTransitions));

// RaceHudMachine::Init (sub_8216C590): state 0 and the transitions, each
// built on the original's 4,400-byte frame (key at +80) and added with
// StateTable::Add. The functor words the original never writes are copied
// from the frame as it does.
void RaceHudMachineInit(Guest& g, RaceHudMachine* m) {
  guest::StackFrame frame(g.ctx, 4400);
  m->machine.state = 0;
  for (size_t i = 0; i < std::size(kTransitions); i++) {
    const Transition& transition = kTransitions[i];
    const uint32_t functor_address = frame.Local(kTransitionSlots[i].functor);
    u32_be* functor = At<u32_be>(functor_address);
    if (transition.function == Transition::kNoHandler) {
      functor[0] = HandlerVtables::kEmpty;
    } else {
      functor[0] = HandlerVtables::kMember;
      functor[1] = AddressOf(m);
      functor[2] = transition.function;
    }
    *At<u32_be>(functor_address - 4) = functor_address;  // Its own target word (unread).
    Handler* handler = At<Handler>(frame.Local(kTransitionSlots[i].handler));
    for (int word = 0; word < 6; word++) {
      handler->object[word] = functor[word];
    }
    handler->next_state = transition.next_state;
    StateKey* key = At<StateKey>(frame.Local(80));
    key->words[0] = transition.state;
    key->words[1] = transition.message;
    key->words[2] = 0;
    key->words[3] = 0;
    handler->target = AddressOf(handler->object);
    AddState(&m->machine, *key, *handler);
  }
}

}  // namespace game

using namespace game;

#define SBX_RACE_HUD_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                \
  if (!SBX_GET(native_race_hud)) {    \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

namespace {
RaceHudMachine* MachineArg(PPCContext& ctx) { return guest::At<RaceHudMachine>(ctx.r3.u32); }
MessageDispatcher* DispatcherArg(PPCContext& ctx) {
  return guest::At<MessageDispatcher>(ctx.r4.u32);
}
}  // namespace

// RaceHud::UpdateCountdown: r3 the HUD. Called from subtick's wrapper
// (src/subtick/per_frame_logic.cpp).
void hooks::NativeRaceHud_UpdateCountdown(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_race_hud)) {
    __imp__sub_82210730(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.fpscr.disableFlushMode();
  RaceHudUpdateCountdown(g, guest::At<RaceHud>(ctx.r3.u32));
}

// RaceHud::RunMovie: r3 the HUD, r4 passed to UiMovie::Run (0 advance, else
// draw only).
extern "C" REX_FUNC(sub_82211F50) {
  SBX_RACE_HUD_FALLBACK(sub_82211F50)
  RaceHudRunMovie(g, guest::At<RaceHud>(ctx.r3.u32), ctx.r4.u32);
}

// RaceHud::RunTimerMovie: r3 the HUD, r4 as RunMovie's.
extern "C" REX_FUNC(sub_82210690) {
  SBX_RACE_HUD_FALLBACK(sub_82210690)
  RunTimerMovie(g, guest::At<RaceHud>(ctx.r3.u32), ctx.r4.u32);
}

// RaceHud::RunTwoBarsMovie: r3 the HUD, r4 as RunMovie's.
extern "C" REX_FUNC(sub_822106E0) {
  SBX_RACE_HUD_FALLBACK(sub_822106E0)
  RaceHud* hud = guest::At<RaceHud>(ctx.r3.u32);
  if (hud->racers_running != 0) {
    g.Call(sub_8211E378, hud->racers_movie, ctx.r4.u32);  // UiMovie::Run
  } else {
    g.Call(sub_8211D440, hud->racers_movie);  // UiMovie::Draw
  }
  g.Call(sub_8211D440, hud->movie_636);  // UiMovie::Draw
}

// RivalLogo::Draw: r3 the logo.
void hooks::NativeRaceHud_RivalLogoDraw(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_race_hud)) {
    __imp__sub_8220F7B0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  RivalLogo* logo = At<RivalLogo>(ctx.r3.u32);
  if ((logo->flags & RivalLogo::kShown) == 0) {
    return;
  }
  // The table look-up takes the key by address.
  guest::StackFrame frame(ctx, 112);
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = logo->movie_key;
  const uint32_t movie = *At<u32_be>(g.Call(sub_8211B5C0, kMovieTable, key));
  const bool running = g.Call(sub_8211E378, movie, 0u) != 0;  // UiMovie::Run
  if (!running) {
    g.Call(sub_8211E0E0, movie, logo->movie_key);  // UiMovie::FinishNamed
    logo->flags |= RivalLogo::kFinished;
  }
}

// --- The machine's handlers: r3 the machine, r4 the dispatcher.

#define SBX_HUD_HANDLER(address, call)        \
  extern "C" REX_FUNC(sub_##address) {        \
    SBX_RACE_HUD_FALLBACK(sub_##address)      \
    [[maybe_unused]] RaceHudMachine* m = MachineArg(ctx); \
    [[maybe_unused]] MessageDispatcher* d = DispatcherArg(ctx); \
    call;                                     \
  }

SBX_HUD_HANDLER(8216A0A0, RaceScreensDestroy(g))
SBX_HUD_HANDLER(8216A0A8, PreRaceUpdate(g, m))
SBX_HUD_HANDLER(8216A138, PreRaceDraw(g, m))
SBX_HUD_HANDLER(8216A1C8, CountdownDraw(g, m))
SBX_HUD_HANDLER(8216A280, StopCountdown(g, m))
SBX_HUD_HANDLER(8216A2F8, AltHudRunMovie(g))
SBX_HUD_HANDLER(8216A308, RaceHudStartMovie2(g, &m->screens->hud))
SBX_HUD_HANDLER(8216A318, Movie2Draw(g, m))
SBX_HUD_HANDLER(8216A358, Movie2Update(g, m))
SBX_HUD_HANDLER(8216A398, RaceHudFinishMovie2(g, &m->screens->hud))
SBX_HUD_HANDLER(8216A3A8, RaceHudStartIntro(g, &m->screens->hud))
SBX_HUD_HANDLER(8216A3B8, RaceHudFinishIntro(g, &m->screens->hud))
SBX_HUD_HANDLER(8216A3C8, IntroUpdate(g, m))
SBX_HUD_HANDLER(8216A450, IntroDraw(g, m))
SBX_HUD_HANDLER(8216A4E0, m->paused_30 = 1)
SBX_HUD_HANDLER(8216A4F0, ClosePause(g, m))
SBX_HUD_HANDLER(8216A570, AfterRaceDraw(g, m))
SBX_HUD_HANDLER(8216A630, OpenPauseByStage(g, m))
SBX_HUD_HANDLER(8216A8C0, CreateScreens(g, m))
SBX_HUD_HANDLER(8216AA40, CountdownUpdate(g, m))
SBX_HUD_HANDLER(8216AB08, StartCountdown(g, m))
SBX_HUD_HANDLER(8216ACA8, RaceDraw(g, m))
SBX_HUD_HANDLER(8216AD60, ToggleView(g, m))
SBX_HUD_HANDLER(8216ADB0, PauseDraw(g, m, false, false))
SBX_HUD_HANDLER(8216AE88, PauseDraw(g, m, true, false))
SBX_HUD_HANDLER(8216AF70, PauseDraw(g, m, true, true))
SBX_HUD_HANDLER(8216B040, CloseResults(g, m))
SBX_HUD_HANDLER(8216B1D0, ShowSplitResults(g, m))
SBX_HUD_HANDLER(8216B2F8, SetUp(g, m))
SBX_HUD_HANDLER(8216B4A8, OpenPause(g, m))
SBX_HUD_HANDLER(8216B578, ResultsDraw(g, m))
SBX_HUD_HANDLER(8216B660, ShowLinkResults(g, m))
SBX_HUD_HANDLER(8216B770, OpenCareerPause(g, m))
SBX_HUD_HANDLER(8216B7C0, RaceUpdate(g, m, d))
SBX_HUD_HANDLER(8216B8E8, OpenRacePause(g, m))
SBX_HUD_HANDLER(8216BA18, PauseUpdate(g, m, d))
SBX_HUD_HANDLER(8216BC30, AfterRaceUpdate(g, m, d))
SBX_HUD_HANDLER(8216BE78, ResultsUpdate(g, m, d))
SBX_HUD_HANDLER(8216BFF8, AwardPrize(g, m))
SBX_HUD_HANDLER(8216C458, OnRaceEnd(g, m))
SBX_HUD_HANDLER(8216C510, EndInCountdown(g, m))
SBX_HUD_HANDLER(8216B574, (void)m)
SBX_HUD_HANDLER(8216BA10, (void)m)

// RaceHudMachine::ShowResults: r4 1 for the career's page.
SBX_HUD_HANDLER(8216B118, ShowResults(g, m, ctx.r4.u32))

// RaceHudMachine::IsFirstDay
extern "C" REX_FUNC(sub_8216B298) {
  SBX_RACE_HUD_FALLBACK(sub_8216B298)
  ctx.r3.u64 = IsFirstDay() ? 1 : 0;
}

// RaceHudMachine::OpponentPrize and ItemBonus: r4 the item.
extern "C" REX_FUNC(sub_8216A6B8) {
  SBX_RACE_HUD_FALLBACK(sub_8216A6B8)
  ctx.r3.s64 = OpponentPrize(ctx.r4.s32);
}

extern "C" REX_FUNC(sub_8216A7D0) {
  SBX_RACE_HUD_FALLBACK(sub_8216A7D0)
  ctx.r3.s64 = ItemBonus(ctx.r4.s32);
}

extern "C" REX_FUNC(sub_8216C590) {
  SBX_RACE_HUD_FALLBACK(sub_8216C590)
  RaceHudMachineInit(g, MachineArg(ctx));
}
