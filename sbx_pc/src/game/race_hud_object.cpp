// The race HUD object and the in-race screens' holder:
// the holder's set-up and teardown, the HUD's movies, gauges, bars, signs,
// panels and ticks. The UI movies' calls go to their native C++ where it is
// declared (FindNode, FinishNamed, LoopNamed, FinishAll), else through their
// overrides.

#include "base/float_convert.h"
#include "game/c_runtime.h"
#include "game/course_tables.h"
#include "game/input.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/online_requests.h"
#include "game/part_catalog.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_states.h"
#include "game/strings.h"
#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/race_hud.h"

#include "base/settings.h"
#include "game/ai_drivers.h"
#include "game/course_scenery.h"
#include "game/data_tables.h"
#include "game/input.h"
#include "game/online_requests.h"
#include "game/physics.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/sound_layer.h"
#include "game/table_refs.h"
#include "game/track_zones.h"
#include "game/ui_movie_text.h"
#include "game/units.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "game/xapi.h"
#include "renderer/buffers.h"
#include "renderer/resource_hooks.h"

#include <cmath>
#include <climits>
#include <utility>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;

// Read-only image data.
constexpr uint32_t kTachCurves = 0x8200CEB0;      // Three 112-byte curves.
constexpr uint32_t kBoostCurve = 0x8200D000;      // 112 bytes.
constexpr uint32_t kSignColors = 0x8200D4F0;      // Two 12-byte colors (red, green, blue).
constexpr uint32_t kSignPanels = 0x8200D508;      // Per zone: three panels' pictures, -1 none.
constexpr uint32_t kMovieAssets = 0x8200CE10;     // The 23 race movies' asset ids.
constexpr uint32_t kFinalizeError = 0x8200CE7C;   // "error ... Race2DManager::Finalize".
constexpr uint32_t kItemDebugText = 0x8200F3C8;
constexpr uint32_t kCourseSignFlags = 0x8200F290;  // The last of 24 tables; the others before it.
constexpr float kNeedleOffset = 125.0f;            // 0x8200F3D8
constexpr float kLowTrailStep = 0.003125f;         // 0x8200F3DC (its float)
constexpr float kLowValueStep = 0.03125f;          // 0x82002A40
constexpr double kTen = 10.0;                      // 0x8200F3E0
constexpr float kBarWidth = 320.0f;                // 0x8200F3E8
constexpr double kLowFraction = 0.25;              // 0x8200F3F0
constexpr float kMaxDistance = 99.9f;              // 0x8200F3F8 (its float)
constexpr float kDistanceScale = 0.001f;           // 0x820029B0 (its float)

// The course sign flag tables (12 bytes a zone) by Race::CourseLayout, as
// offsets from kCourseSignFlags.
constexpr int32_t kCourseSignTables[24] = {
    -7176, -6864, -6240, -6552, -5928, -5616, -5304, -4992, -4680, -4368, -4056, -3744,
    -2808, -2496, -3432, -3120, -2184, -1872, -1560, -1248, -936,  -624,  -312,  0};
constexpr int32_t kNoLayoutTable = 2;  // The table for layout -1.

// Writable guest data.
constexpr uint32_t kStringTable = 0x826B5914;  // [it] the string table.
constexpr uint32_t kSoundManager = 0x826B5960;  // [it] the AudioManager.
constexpr uint32_t kPlayerNames = 0x826B7130;   // 32 bytes a profile, the name at +14.
constexpr uint32_t kLinkMode = 0x826B72E0;      // +4: 1 when the other player's name is in the list.
// The holder's other screens' globals, copied into it.
constexpr uint32_t kPauseMenu = 0x826C7F78;
constexpr uint32_t kSplitPauseMenu = 0x826C7F88;
constexpr uint32_t kAfterRaceMenu = 0x826C7FB0;
constexpr uint32_t kCareerResults = 0x826C7FA8;
constexpr uint32_t kRaceResults = 0x8280DE28;
constexpr uint32_t kSplitResults = 0x8280DE2C;
constexpr uint32_t kSystemLinkMenu = 0x8280DE20;
constexpr uint32_t kRaceDialog = 0x826C7FA4;
constexpr uint32_t kResultsDialog = 0x826C7FB4;

// The words of the other in-race screens these functions set (their objects
// are the race screens' and aren't mapped here).
struct DialogFlags {
  uint8_t unknown_0[32];
  u32_be busy;  // The race dialog is up.
  u32_be confirmed;
};
GUEST_OFFSET(DialogFlags, confirmed, 36);
struct ResultsDialogFlags {
  uint8_t unknown_0[20];
  u32_be waiting;
};
GUEST_OFFSET(ResultsDialogFlags, waiting, 20);
struct SystemLinkFlags {
  uint8_t unknown_0[340];
  u32_be ready;
  u32_be waiting;
  uint8_t unknown_348[4];
  u32_be done;
};
GUEST_OFFSET(SystemLinkFlags, ready, 340);
GUEST_OFFSET(SystemLinkFlags, done, 352);

constexpr uint32_t kRaceStrings = 47;  // The string files the race loads.
constexpr int kRaceMovies = 23;
constexpr uint32_t kWallContacts = 0x07000000;  // RaceHud::Touching's contact groups.
constexpr uint32_t kMirrorTexture = 56;
constexpr uint32_t kMirrorTarget = 11;  // CameraPasses::RenderTarget's.
constexpr uint32_t kItemNames = 4651;   // String ids: an item's or racer's name.
constexpr uint32_t kPlaceNames = 1981;  // + the zone.
constexpr uint32_t kTimeLimit = 0x003BEFE7;  // 59:59.999
constexpr int32_t kTimeNodes2[2] = {32, 49};      // The split screen's clocks.
constexpr int32_t kDistanceNodes2[2] = {27, 44};  // And distances.

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

constexpr uint32_t kLowBarSound = 7;
constexpr uint32_t kWarningSound = 10;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// The image's tables.
struct SignPanels {
  i32_be pictures[3];  // The sign's panels, first to third; -1 none.
};
GUEST_SIZE(SignPanels, 12);
struct SignFlags {
  u32_be second_color[3];  // Each panel's arrow in the second color.
};
GUEST_SIZE(SignFlags, 12);
struct LinkMode {
  uint8_t unknown_0[4];
  u32_be other_listed;  // 1: the other player's name is in the list.
};
struct ProfileName {
  uint8_t unknown_0[14];
  uint16_t name[9];
};
GUEST_SIZE(ProfileName, 32);

// Vehicle::GetSpeedKmh and TachRpm (sub_820BFF60, sub_820BFF78) answer in f1.
double SpeedKmh(Guest& g, Vehicle* vehicle) {
  return double(game::VehicleSpeedKmh(g, vehicle));
}
float TachRpm(Guest& g, Vehicle* vehicle) { return float(game::VehicleRevs(g, vehicle)); }

using base::TruncateToInt32;

float Fused(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }

// --- UI movie calls

MovieNode* Node(uint32_t movie, int32_t sub_scene, int32_t index) {
  return UiMovieFindNode(MovieAt(movie), sub_scene, index);
}
MovieGroup* Group(uint32_t movie, int32_t sub_scene, int32_t index) {
  return reinterpret_cast<MovieGroup*>(Node(movie, sub_scene, index));
}
void SetPicture(MovieNode* node, uint32_t picture) {
  reinterpret_cast<MoviePicture*>(node)->texture_entry = picture;
}
// UiMovie::PlayNamed (sub_8211DC88)
void PlayNamed(Guest& g, uint32_t movie, int32_t named, uint32_t with_next = 0) {
  UiMoviePlayNamed(g, At<UiMovie>(movie), named, with_next, 0u, 0u, 0u);
}
void FinishNamed(Guest& g, uint32_t movie, int32_t named) {
  UiMovieFinishNamed(g, MovieAt(movie), named);
}
void LoopNamed(uint32_t movie, int32_t named) {
  UiMovieMoveNamedAnimation(MovieAt(movie), named, true);
}
// UiMovie::Play, Loop and Finish (sub_8211DB38, sub_8211DF98, sub_8211DFF8)
// on an animation of the movie's root.
void Play(Guest& g, uint32_t movie, int32_t animation) {
  UiMoviePlay(g, At<UiMovie>(movie), -1, animation, 0u, 0u, 0u, 0u);
}
void Loop(Guest& g, uint32_t movie, int32_t animation) {
  UiMovieLoop(At<UiMovie>(movie), -1, animation);
}
void Finish(Guest& g, uint32_t movie, int32_t animation) {
  UiMovieFinish(g, At<UiMovie>(movie), -1, animation);
}
// UiMovie::Run (sub_8211E378): draw_only 1 draws without advancing.
void Run(Guest& g, uint32_t movie, uint32_t draw_only) {
  UiMovieRun(g, At<UiMovie>(movie), draw_only);
}
// UiMovie::SetText and ClearText (sub_8211C3C8, sub_8211C640).
void SetText(Guest& g, uint32_t movie, int32_t index, uint32_t string) {
  UiMovieSetText(g, At<UiMovie>(movie), -1, index, string);
}
void ClearText(Guest& g, uint32_t movie, int32_t index) {
  UiMovieClearText(g, At<UiMovie>(movie), -1, index);
}
// UiMovie::SetChildNameText (sub_8211DAF0) with player 0's name.
void SetPlayerName(Guest& g, uint32_t movie, int32_t index) {
  UiMovieSetChildNameText(g, At<UiMovie>(movie), -1, index, AddressOf(&SaveDataOf(0)->unknown_8));
}
// UiMovies::Find (sub_8211B5C0)
uint32_t MovieById(int32_t id) { return *At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), id)); }

// An item's picture: its category, or for categories 48 and up by its id.
int32_t ItemPicture(int32_t item) {
  const int32_t category = DataItem(item)->category;
  return category < 48 ? category : item - 262;
}

RaceData* Race() { return At<RaceData>(Global(kRaceDataPointer)); }
uint32_t ZoneOwner() { return Global(kTrackZones); }

// TrackZones::IsInside (sub_822891B8)
bool ZoneInside(Guest& g, int32_t zone) { return game::TrackZonesIsInside(g, guest::At<game::TrackZones>(ZoneOwner()), zone) != 0; }

// Whether the AudioManager is playing a cue of bank 0 (slot 14 takes both by
// address, on the guest stack).
bool CuePlaying(Guest& g, uint32_t cue) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* cue_word = At<u32_be>(frame.Local(80));
  u32_be* bank_word = At<u32_be>(frame.Local(84));
  *cue_word = cue;
  *bank_word = 0;
  void* manager = At<void>(Global(kSoundManager));
  return (g.CallVirtual(manager, AudioManagerSlots::kIsCuePlaying, bank_word, cue_word) & 0xFF) != 0;
}
// MenuSound::Play (sub_82110318)
void PlaySound(Guest& g, uint32_t cue) { PlayMenuCue(g, cue); }

// The digits of `value` on a group's children (the last child the ones);
// leading zeros show nothing (0). `offset` is added to each digit.
void SetDigits(uint32_t movie, int32_t sub_scene, MovieGroup* group, int32_t value) {
  for (int32_t k = group->child_count - 1; k >= 0; k--) {
    const int32_t digit = value % 10;
    MovieNode* node = Node(movie, sub_scene, group->first_child + k);
    const int32_t places = group->child_count - k - 1;
    if (digit == 0 && places > 0 && value < TruncateToInt32(PowInt(kTen, places))) {
      SetPicture(node, 0);
      continue;
    }
    SetPicture(node, digit + 1);
    value /= 10;
  }
}

// A time word's minutes, seconds and thousandths on nodes base + 0-1, 2-3
// and 4-6 of a movie's root, each digit + `offset`.
void SetTimeDigits(uint32_t movie, uint32_t time, int32_t base, int32_t offset, bool by_minutes) {
  const int32_t minutes = int32_t((time >> 16) & 0x7FFF);
  int32_t value = minutes > 59 ? 59 : minutes;
  for (int32_t k = 1; k >= 0; k--) {
    const int32_t digit = value % 10;
    SetPicture(Node(movie, -1, base + k), digit + offset);
    value /= 10;
  }
  // The splits clamp the seconds and thousandths by the minutes.
  value = int32_t((time >> 10) & 0x3F);
  if ((by_minutes ? minutes : value) > 59) {
    value = 59;
  }
  for (int32_t k = 3; k >= 2; k--) {
    const int32_t digit = value % 10;
    SetPicture(Node(movie, -1, base + k), digit + offset);
    value /= 10;
  }
  value = int32_t(time & 0x3FF);
  if ((by_minutes ? minutes > 59 : value > 999)) {
    value = 999;
  }
  for (int32_t k = 6; k >= 4; k--) {
    const int32_t digit = value % 10;
    SetPicture(Node(movie, -1, base + k), digit + offset);
    value /= 10;
  }
}

// A bar's start: empty, its target and trail the racer's value.
void ResetBar(HudBar* bar, int32_t full) {
  const float value = float(full);
  bar->min = 0.0f;
  bar->value = 0.0f;
  bar->low_playing = 0;
  bar->trail_shown = 0;
  bar->max = value;
  bar->target = value;
  bar->trail = value;
  bar->value_step = value * kLowValueStep;
  bar->trail_step = value * kLowTrailStep;
}

// Hides every child of a group of the movie's root.
void HideChildren(uint32_t movie, MovieGroup* group) {
  for (int32_t i = group->first_child; i < group->first_child + group->child_count; i++) {
    Node(movie, -1, i)->visible = 0;
  }
}
void ClearChildAlphas(uint32_t movie, MovieGroup* group) {
  for (int32_t i = 0; i < group->child_count; i++) {
    Node(movie, -1, group->first_child + i)->alpha = 0.0f;
  }
}

// A sign panel's arrow node: one of the two colors and the highlight node shown.
void SetArrow(MovieNode* arrow, MovieNode* highlight, bool second) {
  const i32_be* color = At<i32_be>(kSignColors + (second ? 12 : 0));
  arrow->red = color[0];
  arrow->green = color[1];
  arrow->blue = color[2];
  highlight->visible = second ? 1 : 0;
}

// --- Time words (LapRecord)

// Time::Clamp (sub_820FF8E0)
uint32_t ClampTime(Guest& g, uint32_t time) { return game::TimeClamp(time); }

// LapRecord::Sum (sub_820FF620): its times, each clamped.
uint32_t LapSum(Guest& g, const LapRecord* lap) {
  uint32_t total = 0;
  for (uint32_t i = 0; i < lap->count; i++) {
    total = HudTimeAdd(g, total, ClampTime(g, lap->times[i]));
  }
  return ClampTime(g, total);
}

// LapRecord::Clear (sub_820FF6F0): 15 times of 10:00.000, the best
// -9:59.999 and 99 hits.
void LapClear(Guest& g, LapRecord* lap) {
  game::crt::FillMemory(guest::AddressOf(lap), 0u, 64u);  // memset
  lap->count = 0;
  lap->unknown_64 = 0;
  lap->car_hits = 0;
  lap->track_hits = 0;
  for (int i = 0; i < 15; i++) {
    lap->times[lap->count] = 0x000A0000;
    lap->count = lap->count + 1;
  }
  lap->unknown_64 = 0x8009EFE7;
  lap->track_hits = 99;
  lap->car_hits = 99;
}

// LapRecord::Total (sub_820FF778): the times' sum and +64.
uint32_t LapTotal(Guest& g, const LapRecord* lap) {
  return ClampTime(g, HudTimeAdd(g, LapSum(g, lap), lap->unknown_64));
}

// --- The panels

void SetUpRacers(Guest& g, RaceHud* hud);     // sub_82211C88
void SetUpTimer(Guest& g, RaceHud* hud);      // sub_82210150
void SetUpSplits(Guest& g, RaceHud* hud);     // sub_822129F0
void SetUpTwoBars(Guest& g, RaceHud* hud);    // sub_82213308
void SetUpMode4(RaceHud* hud);                // sub_82210340

}  // namespace

// HudCurve::Eval: x out of range leaves the output as it was.
void HudCurveEval(HudCurve* curve, float x) {
  curve->input = x;
  if (x > curve->max_x) {
    curve->input = curve->max_x;
    return;
  }
  if (x < curve->min_x) {
    curve->input = curve->min_x;
    return;
  }
  float y = 0.0f;
  for (int32_t i = 0; i < curve->count - 1; i++) {
    const HudCurve::Point& a = curve->points[i];
    const HudCurve::Point& b = curve->points[i + 1];
    if (x < a.x || x > b.x) {
      continue;
    }
    const float t = (x - a.x) / (a.x - b.x);
    y = Fused(t, a.y - b.y, a.y);
    break;
  }
  curve->output = y;
}

void HudBarStep(HudBar* bar, int32_t target_value) {
  const float value = bar->value;
  const float trail = bar->trail;
  const float target = float(target_value);
  bar->target = target;
  const float to_value = target - value;
  const float to_trail = target - trail;
  const int32_t value_direction = to_value < 0.0f ? -1 : 1;
  const int32_t trail_direction = to_trail < 0.0f ? -1 : 1;
  const float value_sign = float(value_direction);
  const float trail_sign = float(trail_direction);
  const float value_gap = value_sign * to_value;
  const float trail_gap = trail_sign * to_trail;
  const float value_step = bar->value_step;
  bar->value = value_gap > value_step ? Fused(value_step, value_sign, value)
                                      : Fused(value_sign, value_gap, value);
  const float trail_step = bar->trail_step;
  bar->trail = trail_gap > trail_step ? Fused(trail_step, trail_sign, trail)
                                      : Fused(trail_sign, trail_gap, trail);
  const float max = bar->max;
  if (bar->value > max) {
    bar->value = max;
  }
  const float min = bar->min;
  if (bar->value < min) {
    bar->value = min;
  }
  if (bar->trail > max) {
    bar->trail = max;
  }
  if (bar->trail < min) {
    bar->trail = min;
  }
  const float new_value = bar->value;
  const float new_trail = bar->trail;
  bar->rising = (new_value < new_trail || target < new_value || trail_direction < 0) ? 0 : 1;
  if (new_value == new_trail) {
    bar->trail_shown = 0;
  }
}

void HudBarSnap(HudBar* bar) {
  bar->trail = bar->value;
  bar->trail_shown = 1;
}

double PowInt(double x, int32_t n) {
  uint32_t bits = n < 0 ? uint32_t(-int64_t(n)) : uint32_t(n);
  double result = 1.0;  // 0x82002210
  for (;;) {
    if (bits & 1) {
      result *= x;
    }
    bits >>= 1;
    if (bits == 0) {
      break;
    }
    x *= x;
  }
  return n < 0 ? 1.0 / result : result;
}

bool RaceHudTouching(Guest& g, uint32_t player) {
  CollisionObject* object = VehicleGet(player)->dynamics.collision_object;
  if (object == nullptr) {
    return false;
  }
  return CollisionObjectFirstContact(object, kWallContacts) != nullptr;  // CollisionObject::FirstContact
}

// --- Set-up

void RaceHudInit(Guest& g, RaceHud* hud) {
  hud->racers_movie = MovieById(10);
  hud->dashboard_movie = MovieById(0);
  hud->countdown_movie = MovieById(11);
  hud->warning_movie = MovieById(3);
  hud->movie_620 = MovieById(2);
  hud->timer_movie = MovieById(13);
  hud->intro_movie = MovieById(1);
  hud->splits_movie = MovieById(12);
  hud->mirror_texture = 0;
  hud->movie_636 = MovieById(19);
}

// Every dashboard node faded out, the mirror hidden, no item.
void RaceHudReset(RaceHud* hud) {
  ClearChildAlphas(hud->dashboard_movie, Group(hud->dashboard_movie, -1, 1));
  Node(hud->dashboard_movie, -1, 5)->alpha = 0.0f;
  hud->recording_full = 0;
  hud->item = -1;
  Node(hud->dashboard_movie, -1, 19)->visible = 0;
}

void RaceHudSetPlayer(Guest& g, RaceHud* hud, uint32_t player) {
  hud->player = player;
  hud->vehicle = VehicleGet(player);
}

void RaceHudClearWarning(RaceHud* hud) { hud->warning = 0; }

// The original copies all three tachometer curves to its frame (memcpy),
// then the car's from there into the HUD's curve.
void CopyTachCurve(Guest& g, uint32_t frame_copies, uint32_t curves, HudCurve* to, uint32_t curve) {
  for (uint32_t i = 0; i < 3; i++) {
    renderer::Memcpy(g, frame_copies + 112 * i, curves + 112 * i, 112u);  // memcpy
  }
  renderer::Memcpy(g, AddressOf(to), frame_copies + 112 * curve, 112u);  // memcpy
}

// The tachometer's curve and face by the player's car and engine stage, and
// the boost curve; both at 0.
void RaceHudSetUpGauges(Guest& g, RaceHud* hud) {
  guest::StackFrame frame(g.ctx, 480);
  const Car& car = Race()->racers.records[hud->player].car;
  // An addon engine part shows as its From stage (game/part_catalog.h).
  const int32_t stage = part_catalog::ShownLevel(int32_t(uint32_t(car.car_id)), launcher::parts::Kind::kEngine,
                                                 car.setup.engine_stage);
  const uint32_t kind = stage < 3 ? 0 : stage < 7 ? 1 : 2;
  const TachFaces* faces = &tables::kTachFaces[car.car_id];
  const uint32_t face = faces->faces[kind];
  CopyTachCurve(g, frame.Local(80), kTachCurves, &hud->tach_curve, faces->curve);
  HudCurveEval(&hud->tach_curve, 0.0f);
  SetPicture(Node(hud->dashboard_movie, 0, 8), face);
  renderer::Memcpy(g, AddressOf(&hud->boost_curve), kBoostCurve, 112u);  // memcpy
  HudCurveEval(&hud->boost_curve, 0.0f);
}

void RaceHudResetNitrous(RaceHud* hud) {
  hud->nitrous_full = hud->vehicle->dynamics.nitrous_left;
  hud->nitrous = hud->vehicle->dynamics.nitrous_left;
  hud->nitrous_empty = 0.0f;
}

// RaceHud::ShowGauge (sub_82210A90): an extra gauge slot's two nodes (the
// alternate HUD's in its sub-scene 7).
static void ShowGauge(uint32_t movie, int32_t sub_scene, int32_t slot, uint32_t shown) {
  MovieNode* digits = Node(movie, sub_scene, slot + 12);
  MovieNode* label = Node(movie, sub_scene, slot + 9);
  digits->visible = shown;
  label->visible = shown;
}

// The extra gauges the car's tuning parts fit: kind 1 the float gauge (car
// 10 always has it), kinds 2 to 4 one each, given to the slots from the last.
// Which gauges the car fits into three slots; returns whether it has the
// float gauge.
static uint32_t AssignGauges(Vehicle* vehicle, i32_be* slots) {
  uint32_t has_float = 0;
  uint32_t fitted[RaceHud::kGaugeSlots] = {0, 0, 0};
  for (const TuningSlot& part : vehicle->car->setup.slots_176) {
    switch (part.unknown_8) {
      case 1:
        has_float = 1;
        break;
      case 2:
        fitted[0] = 1;
        break;
      case 3:
        fitted[1] = 1;
        break;
      case 4:
        fitted[2] = 1;
        break;
      default:
        break;
    }
  }
  if (vehicle->car->car_id == 10) {
    has_float = 1;
  }
  for (int32_t slot = RaceHud::kGaugeSlots - 1; slot >= 0; slot--) {
    slots[slot] = RaceHud::kNoGauge;
    for (int32_t kind = 0; kind < RaceHud::kGaugeSlots; kind++) {
      if (fitted[kind] == 1) {
        fitted[kind] = 0;
        slots[slot] = kind;
        break;
      }
    }
  }
  return has_float;
}

void RaceHudSetUpExtraGauges(RaceHud* hud) {
  hud->has_float_gauge = 0;
  if (AssignGauges(hud->vehicle, hud->gauge_slots) != 0) {
    hud->has_float_gauge = 1;
  }
  for (int32_t slot = 0; slot < RaceHud::kGaugeSlots; slot++) {
    ShowGauge(hud->dashboard_movie, 0, slot, uint32_t(hud->gauge_slots[slot]) < 3 ? 1 : 0);
  }
  Node(hud->dashboard_movie, 0, 1)->visible = hud->show_extra_gauges & hud->has_float_gauge;
}

// The rear-view mirror: the camera passes' target 11 swapped in as the
// dashboard's texture 56 (the one swapped out put back first).
void RaceHudSetUpMirror(Guest& g, RaceHud* hud) {
  if (hud->mirror_texture != 0) {
    UiMovieSwapTexture(At<UiMovie>(hud->dashboard_movie), kMirrorTexture, hud->mirror_texture);  // UiMovie::SwapTexture
  }
  hud->mirror_target = game::CameraPassesRenderTarget(kMirrorTarget);  // CameraPasses::RenderTarget
  struct LevelDesc {
    uint8_t unknown_0[24];
    u32_be width;
    u32_be height;
  };
  guest::StackFrame frame(g.ctx, 144);
  LevelDesc* desc = At<LevelDesc>(frame.Local(80));
  renderer::device::GetTextureLevelDesc(
      At<renderer::device::TextureHeader>(hud->mirror_target), 0u,
      reinterpret_cast<renderer::device::SurfaceDescription*>(desc));  // Texture::GetLevelDesc
  hud->mirror_width = desc->width;
  hud->mirror_height = desc->height;
  hud->mirror_texture =
      UiMovieSwapTexture(At<UiMovie>(hud->dashboard_movie), kMirrorTexture, AddressOf(&hud->mirror_target));
}

// The HUD options from player 0's save data, and the nodes they show.
void RaceHudApplyOptions(RaceHud* hud) {
  const u32_be* options = SaveDataOf(0)->options.unknown_0;
  const bool mirror_shown = hud->mirror_shown != 0;
  hud->show_node3 = options[0];
  hud->show_node1 = options[1];
  hud->show_extra_gauges = options[2];
  hud->show_mirror = options[3];
  const uint32_t dashboard = hud->dashboard_movie;
  if (mirror_shown) {
    Node(dashboard, -1, 4)->visible = hud->show_mirror;
  }
  Node(dashboard, -1, 3)->visible = hud->show_node3;
  Node(dashboard, 0, 3)->visible = hud->show_extra_gauges;
  Node(dashboard, 0, 4)->visible = hud->show_extra_gauges;
  Node(dashboard, 0, 1)->visible = hud->has_float_gauge & hud->show_extra_gauges;
  Node(dashboard, -1, 1)->visible = hud->show_node1;
}

// The course's sign arrows and the track zones made; no zone yet.
// The original lists the 24 tables' addresses on its frame and indexes them
// by the layout unchecked (any other layout reads the frame beyond).
void RaceHudSetUpSigns(Guest& g, RaceHud* hud) {
  guest::StackFrame frame(g.ctx, 320);
  const uint32_t tables = frame.Local(80);
  for (uint32_t i = 0; i < 24; i++) {
    *Element<u32_be>(tables, i) = uint32_t(int32_t(kCourseSignFlags) + kCourseSignTables[i]);
  }
  const int32_t layout = int32_t(RaceCourseLayout(g));  // Race::CourseLayout
  hud->sign_flags =
      layout == -1 ? uint32_t(int32_t(kCourseSignFlags) + kCourseSignTables[kNoLayoutTable])
                   : uint32_t(*Element<u32_be>(tables, uint32_t(layout)));
  game::TrackZonesCreate(g);  // TrackZones::Create
  hud->sign_zone = -1;
  hud->place_zone = -1;
  hud->signs_on = 1;
}

void RaceHudTearDown(Guest& g, RaceHud* hud) {
  TrackZonesDestroy(g);
  if (hud->mirror_texture == 0) {
    return;
  }
  UiMovieSwapTexture(At<UiMovie>(hud->dashboard_movie), kMirrorTexture, hud->mirror_texture);  // UiMovie::SwapTexture
}

// --- Movies

void RaceHudStartCountdown(Guest& g, RaceHud* hud) {
  hud->counting_down = 1;
  UiMoviePlay(g, At<UiMovie>(hud->countdown_movie), -1, 0u, 0u, 0u, 0u, 0u);
}

void RaceHudStopCountdown(Guest& g, RaceHud* hud) {
  hud->counting_down = 0;
  Finish(g, hud->countdown_movie, 0);
}

void RaceHudRunCountdown(Guest& g, RaceHud* hud) { Run(g, hud->countdown_movie, 1); }

void RaceHudStartIntro(Guest& g, RaceHud* hud) {
  PlayNamed(g, hud->intro_movie, 0);
  LoopNamed(hud->intro_movie, 0);
}
void RaceHudFinishIntro(Guest& g, RaceHud* hud) { FinishNamed(g, hud->intro_movie, 0); }
void RaceHudRunIntro(Guest& g, RaceHud* hud) { Run(g, hud->intro_movie, 0); }

void RaceHudStartMovie2(Guest& g, RaceHud* hud) {
  PlayNamed(g, hud->movie_620, 0);
  LoopNamed(hud->movie_620, 0);
}
void RaceHudFinishMovie2(Guest& g, RaceHud* hud) { FinishNamed(g, hud->movie_620, 0); }
void RaceHudRunMovie2(Guest& g, RaceHud* hud) { Run(g, hud->movie_620, 0); }

// The dashboard, and the mirror when it's shown.
void RaceHudDraw(Guest& g, RaceHud* hud) {
  Run(g, hud->dashboard_movie, 0);
  if (hud->mirror_shown == 0 || hud->show_mirror == 0) {
    return;
  }
  UiMovieDrawMirror(g, reinterpret_cast<MoviePrimitive*>(Node(hud->dashboard_movie, -1, 19)));
}

// The wrong way warning: its sound unless it's already playing.
void RaceHudRunWarning(Guest& g, RaceHud* hud) {
  if (hud->warning == 0) {
    return;
  }
  if (!CuePlaying(g, kWarningSound)) {
    PlaySound(g, kWarningSound);
  }
  Run(g, hud->warning_movie, 0);
}

void RaceHudDrawWarning(Guest& g, RaceHud* hud) {
  if (hud->warning == 0) {
    return;
  }
  Run(g, hud->warning_movie, 1);
}

// The item won: the racers' movie, then an empty debug print (sub_821611F0).
void RaceHudRunItem(Guest& g, RaceHud* hud) {
  if (hud->item == -1) {
    return;
  }
  Run(g, hud->racers_movie, 0);
  game::crt::EmptyFunction();
}

// RaceHud::ShowItem (sub_822113A0): -1 shows the racers' pictures and texts,
// an item hides them and shows its name and picture.
static void ShowItem(Guest& g, RaceHud* hud, int32_t item) {
  const bool none = item == -1;
  const uint32_t movie = hud->racers_movie;
  uint32_t chunk = MovieAt(movie)->live.address;
  for (;;) {
    MovieNode* node = At<MovieNode>(chunk);
    const uint32_t tag = node->tag;
    if (tag == kTagEnd) {
      break;
    }
    if (tag == kTagPrimitive || tag == kTagPicture || tag == kTagText) {
      node->visible = none ? 1 : 0;
    }
    chunk += node->size;
  }
  if (none) {
    return;
  }
  MovieNode* name = Node(movie, -1, 19);
  MovieNode* picture = Node(movie, 5, 0);
  name->visible = 1;
  Node(movie, -1, 5)->visible = 1;
  picture->visible = 1;
  UiMovieSetNodeText(g, At<UiMovie>(movie), name, uint32_t(item) + kItemNames);
  SetPicture(picture, ItemPicture(item));
}

void RaceHudUpdateItem(Guest& g, RaceHud* hud) {
  const uint32_t item = HudProgressItem();
  if (uint32_t(hud->item) == item) {
    return;
  }
  hud->item = item;
  ShowItem(g, hud, int32_t(item));
}

// --- Gauges

// The speed the HUD shows: km/h, or mph with units = imperial (truncated,
// as the km/h readout is).
uint32_t ShownSpeed(uint32_t kmh) { return units::ShownSpeed(kmh); }

// RaceHud::SetSpeed (sub_82211FC8): up to 999.
static void SetSpeed(RaceHud* hud, uint32_t speed) {
  speed = ShownSpeed(speed);
  if (speed > 999) {
    return;
  }
  SetDigits(hud->dashboard_movie, -1, Group(hud->dashboard_movie, -1, 9), int32_t(speed));
}

// RaceHud::GaugeFloat (sub_82212098): 0.0 to under 10.0 as d.d (node 2 the point).
static void GaugeFloat(uint32_t movie, int32_t sub_scene, float value, int32_t slot) {
  if (!(value < 10.0f) || value < 0.0f) {  // 0x82001FB0, 0x82000A24
    return;
  }
  int32_t whole = TruncateToInt32(value);
  const int32_t tenths = TruncateToInt32(float(value * 10.0f)) % 10;
  MovieGroup* group = Group(movie, sub_scene, slot + 12);
  for (int32_t k = group->child_count - 1; k >= 0; k--) {
    MovieNode* node = Node(movie, sub_scene, group->first_child + k);
    if (k == 3) {
      SetPicture(node, tenths + 1);
      continue;
    }
    if (k == 2) {
      SetPicture(node, 11);
      continue;
    }
    const int32_t digit = whole % 10;
    if (k != 1 && digit == 0) {
      const int32_t places = group->child_count - k - 1;
      if (places > 0 && value < float(TruncateToInt32(PowInt(kTen, places)))) {
        SetPicture(node, 0);
        continue;
      }
    }
    SetPicture(node, digit + 1);
    whole /= 10;
  }
  SetPicture(Node(movie, sub_scene, slot + 9), 0);
}

// RaceHud::GaugeInt119 and GaugeInt149 (sub_82212218, sub_82212308).
static void GaugeInt(uint32_t movie, int32_t sub_scene, uint32_t value, int32_t slot, uint32_t most,
                     uint32_t label) {
  if (value > most) {
    return;
  }
  MovieGroup* group = Group(movie, sub_scene, slot + 12);
  int32_t rest = int32_t(value);
  for (int32_t k = group->child_count - 1; k >= 0; k--) {
    const int32_t digit = rest % 10;
    MovieNode* node = Node(movie, sub_scene, k + group->first_child);
    const int32_t places = group->child_count - k - 1;
    if (digit == 0 && places > 0 && rest < TruncateToInt32(PowInt(kTen, places))) {
      SetPicture(node, 0);
      continue;
    }
    SetPicture(node, digit + 1);
    rest /= 10;
  }
  MovieNode* node = Node(movie, sub_scene, slot + 9);
  if (label == 2) {
    node->visible = 1;
  }
  SetPicture(node, label);
}

// RaceHud::UpdateExtraGauges (sub_82212EB8)
static void UpdateExtraGauges(uint32_t movie, int32_t sub_scene, const i32_be* slots, float power,
                              uint32_t oil, uint32_t water) {
  for (int32_t slot = 0; slot < RaceHud::kGaugeSlots; slot++) {
    switch (uint32_t(slots[slot])) {
      case RaceHud::kGaugeFloat:
        GaugeFloat(movie, sub_scene, power, slot);
        break;
      case RaceHud::kGaugeInt119:
        GaugeInt(movie, sub_scene, oil, slot, 119, 1);
        break;
      case RaceHud::kGaugeInt149:
        GaugeInt(movie, sub_scene, water, slot, 149, 2);
        break;
      default:
        break;
    }
  }
}

// RaceHud::SetGear (sub_82210B38): frames 0-4 gears 1-5, 7 sixth, 5 neutral, 6 reverse.
static void SetGear(MovieNode* node, int32_t gear) {
  int32_t frame;
  if (gear > 0) {
    frame = gear == 6 ? 7 : gear - 1;
  } else {
    frame = gear == 0 ? 5 : 6;
  }
  SetPicture(node, frame);
}

// RaceHud::SetTach and SetBoost (sub_82210AE0, sub_82210BA0): the needles.
static void SetTach(RaceHud* hud, float value) {
  HudCurveEval(&hud->tach_curve, value);
  Node(hud->dashboard_movie, 0, 7)->rotation = hud->tach_curve.output + kNeedleOffset;
}
static void SetBoost(RaceHud* hud, float value) {
  HudCurveEval(&hud->boost_curve, value);
  Node(hud->dashboard_movie, 0, 5)->rotation = hud->boost_curve.output;
}

// RaceHud::SetNitrous (sub_82212400): node 35 scaled by what's left.
static void SetNitrous(RaceHud* hud, float value) {
  MovieNode* node = Node(hud->dashboard_movie, -1, 35);
  const float empty = hud->nitrous_empty;
  hud->nitrous = value;
  if (!(value > empty)) {
    node->visible = 0;
    return;
  }
  node->visible = 1;
  node->scale_x = hud->nitrous / (hud->nitrous_full - hud->nitrous_empty);
}

// --- Signs

// RaceHud::UpdateSign (sub_82210C88): the expressway sign by the first zone
// of 0-31 the car is in. Each of its three panels slides in, out, or out and
// in again with its new picture; an arrow's color is by the course's flags
// (picture 13's by `highlight` or race mode 6).
static void UpdateSign(Guest& g, RaceHud* hud, uint32_t highlight) {
  struct Panel {
    int32_t picture_node;
    int32_t arrow_node;
    int32_t highlight_node;
    int32_t in_animation;
    int32_t out_animation;
    bool special;  // Picture 13's arrow is by `highlight`.
  };
  // The sign's panels in the table's order.
  static constexpr Panel kPanels[3] = {
      {29, 30, 28, 0, 1, true},
      {26, 27, 25, 2, 3, false},
      {23, 24, 22, 4, 5, true},
  };
  const bool special_on = highlight != 0 || Race()->race_mode == 6;
  const uint32_t dashboard = hud->dashboard_movie;
  const int32_t old_zone = hud->sign_zone;
  int32_t old_pictures[3] = {-1, -1, -1};
  if (old_zone != -1) {
    const SignPanels* panels = Element<SignPanels>(kSignPanels, uint32_t(old_zone));
    for (int i = 0; i < 3; i++) {
      old_pictures[i] = panels->pictures[i];
    }
    if (ZoneInside(g, old_zone) && hud->signs_on == 1) {
      // Still in the zone: the special panels' arrows follow `highlight`.
      for (int i : {2, 0}) {
        if (old_pictures[i] != 13) {
          continue;
        }
        MovieNode* arrow = Node(dashboard, -1, kPanels[i].arrow_node);
        MovieNode* lit = Node(dashboard, -1, kPanels[i].highlight_node);
        SetArrow(arrow, lit, special_on);
      }
      return;
    }
  }
  int32_t zone = -1;
  if (hud->signs_on == 1) {
    for (int32_t z = 0; z < 32; z++) {
      if (ZoneInside(g, z)) {
        zone = z;
        break;
      }
    }
  }
  if (zone == hud->sign_zone) {
    return;
  }
  hud->sign_zone = zone;
  uint32_t flags[3] = {0, 0, 0};
  if (zone < 26) {  // -1 included: the word before the table.
    const SignFlags* course_flags = Element<SignFlags>(hud->sign_flags, uint32_t(zone));
    for (int i = 0; i < 3; i++) {
      flags[i] = course_flags->second_color[i];
    }
  }
  int32_t pictures[3] = {-1, -1, -1};
  if (zone != -1) {
    const SignPanels* panels = Element<SignPanels>(kSignPanels, uint32_t(zone));
    for (int i = 0; i < 3; i++) {
      pictures[i] = panels->pictures[i];
    }
  }
  for (int i : {2, 1, 0}) {
    const Panel& panel = kPanels[i];
    const int32_t picture = pictures[i];
    const int32_t old = old_pictures[i];
    if (picture == old) {
      continue;
    }
    MovieNode* node = Node(dashboard, -1, panel.picture_node);
    if (old == -1) {
      SetPicture(node, picture);
      FinishNamed(g, dashboard, panel.out_animation);
      PlayNamed(g, dashboard, panel.in_animation, 1);
      MovieNode* arrow = Node(dashboard, -1, panel.arrow_node);
      MovieNode* lit = Node(dashboard, -1, panel.highlight_node);
      const bool second = panel.special && picture == 13 ? special_on : flags[i] != 0;
      SetArrow(arrow, lit, second);
    } else if (picture == -1) {
      FinishNamed(g, dashboard, panel.in_animation);
      PlayNamed(g, dashboard, panel.out_animation, 1);
    } else {
      SetPicture(node, picture);
      FinishNamed(g, dashboard, panel.out_animation);
      FinishNamed(g, dashboard, panel.in_animation);
      PlayNamed(g, dashboard, panel.out_animation, 1);
      FinishNamed(g, dashboard, panel.out_animation);
      PlayNamed(g, dashboard, panel.in_animation, 1);
    }
  }
}

// RaceHud::UpdatePlaceName (sub_82211278): node 17's text by the first zone
// of 32-69 the car is in.
static void UpdatePlaceName(Guest& g, RaceHud* hud) {
  if (hud->place_zone != -1 && ZoneInside(g, hud->place_zone)) {
    return;
  }
  int32_t zone = -1;
  for (int32_t z = 32; z < 70; z++) {
    if (ZoneInside(g, z)) {
      zone = z;
      break;
    }
  }
  if (zone == hud->place_zone) {
    return;
  }
  if (zone == -1) {
    ClearText(g, hud->dashboard_movie, 17);
  } else {
    SetText(g, hud->dashboard_movie, 17, uint32_t(zone) + kPlaceNames);
  }
  hud->place_zone = zone;
}

// RaceHud::UpdateSigns (sub_82212480): not on a place without route zones
// (CoursePlaces: the test course, courses 8 to 10).
static void UpdateSigns(Guest& g, RaceHud* hud, uint32_t highlight) {
  if (!game::courses::RaceHasZones()) {
    return;
  }
  game::TrackZonesUpdate(g, guest::At<game::TrackZones>(ZoneOwner()));  // TrackZones::Update
  UpdateSign(g, hud, highlight);
  UpdatePlaceName(g, hud);
}

// --- The panels

// RaceHud::SetTime (sub_822114B8): the timer's time, at most 59:59.999.
static void SetTime(RaceHud* hud, uint32_t time) {
  if ((time & 0x7FFF0000) > 0x003B0000) {
    time = (time & 0x80000000) | (kTimeLimit & 0x7FFFFFFF);
  }
  SetTimeDigits(hud->timer_movie, time, 14, 1, false);
}

// The splits' time digits (sub_822115C8 + 1, sub_822116D0 + 2).
static void SetSplitTime(RaceHud* hud, uint32_t time, int32_t base) {
  SetTimeDigits(hud->splits_movie, time, base, 1, true);
}
static void SetSplitLapTime(RaceHud* hud, uint32_t time, int32_t base) {
  SetTimeDigits(hud->splits_movie, time, base, 2, true);
}

// SplitHud::SetTime and SetDistance (sub_82214210, sub_82214360): a
// player's, on movie 15.
static void SplitSetTime(int32_t player, uint32_t time);
static void SplitSetDistance(int32_t player, double distance);

// RaceHud::SetDistance (sub_822127B8): the distance left, 0.0 to 99.9 as dd.d,
// the tenths rounded up.
static void DistanceDigits(uint32_t movie, int32_t base, double distance);
static void SetDistance(RaceHud* hud, double distance) {
  DistanceDigits(hud->timer_movie, 9, distance);
}

// The distance's digits on nodes base + 0 to 2 of a movie's root.
static void DistanceDigits(uint32_t movie, int32_t base, double distance) {
  distance = units::ShownDistance(distance);  // km, or miles
  if (distance < 0.0) {
    distance = 0.0;
  }
  if (distance > kMaxDistance) {
    distance = kMaxDistance;
  }
  int32_t whole = TruncateToInt32(distance);
  const int32_t tenths = TruncateToInt32(float(distance * 10.0f));  // 0x82001FB0
  const int32_t hundredths = TruncateToInt32(float(distance * 100.0f));  // 0x82002A10
  int32_t tenth = tenths % 10;
  if (hundredths % 10 > 0) {
    tenth++;
    if (tenth == 10) {
      tenth = 0;
      whole++;
    }
  }
  for (int32_t k = 2; k >= 0; k--) {
    MovieNode* node = Node(movie, -1, base + k);
    if (k == 2) {
      SetPicture(node, tenth + 1);
      continue;
    }
    const int32_t digit = whole % 10;
    if (digit == 0 && 1 - k > 0 && whole < TruncateToInt32(PowInt(kTen, 1 - k))) {
      SetPicture(node, 0);
      continue;
    }
    SetPicture(node, digit + 1);
    whole /= 10;
  }
}

// RaceHud::UpdateRacerBar (sub_822124F8): a racer's bar stepped toward its
// value, its four nodes (the bar, the trail, the full bar, the low bar) shown
// and scaled; low bars flash (bar 0 with a sound).
static void UpdateRacerBar(Guest& g, RaceHud* hud, int32_t index, int32_t racer) {
  HudBar* bar = &hud->bars[index];
  const int32_t target = int32_t(hud->entry->parts[racer].unknown_784);
  if (bar->trail_shown == 0 && RaceHudTouching(g, uint32_t(racer))) {
    bar->trail_shown = 1;
    bar->trail = bar->value;
  }
  HudBarStep(bar, target);
  const uint32_t movie = hud->racers_movie;
  MovieGroup* group = Group(movie, -1, index + 1);
  MovieNode* value_node = Node(movie, -1, group->first_child + 1);
  MovieNode* full_node = Node(movie, -1, group->first_child + 3);
  MovieNode* trail_node = Node(movie, -1, group->first_child + 2);
  MovieNode* low_node = Node(movie, -1, group->first_child + 4);
  const float bar_target = bar->target;
  if (!(bar_target > bar->min)) {
    value_node->visible = 0;
    full_node->visible = 0;
    low_node->visible = 0;
    if (bar->low_playing != 0) {
      Finish(g, movie, index);
    }
  } else if (!(double(bar_target) > double(bar->max) * kLowFraction)) {
    value_node->visible = 0;
    full_node->visible = 0;
    low_node->visible = 1;
    hud->racers_running = 1;
    if (bar->low_playing == 0) {
      bar->low_playing = 1;
      Play(g, movie, index);
      Loop(g, movie, index);
    }
    if (index == 0 && !CuePlaying(g, kLowBarSound)) {
      PlaySound(g, kLowBarSound);
    }
  } else {
    value_node->visible = bar->rising != 0 ? 0 : 1;
    full_node->visible = 1;
    low_node->visible = 0;
  }
  trail_node->visible = bar->trail_shown == 1 ? 1 : 0;
  full_node->scale_x = bar->value / (bar->max - bar->min);
  value_node->scale_x = bar->value / (bar->max - bar->min);
  trail_node->scale_x = (bar->trail - bar->value) / (bar->max - bar->min);
  low_node->scale_x = bar->value / (bar->max - bar->min);
  if (index == 0) {
    const float trail_share = bar->trail / (bar->max - bar->min);
    trail_node->x = Fused(1.0f - trail_share, kBarWidth, value_node->x);
  } else {
    trail_node->x = Fused(value_node->scale_x, kBarWidth, value_node->x);
  }
}

// RaceHud::ShowSplits (sub_82212910): a lap record's first four times
// summed up on nodes 41, 49, 57 and 65; the rest cleared.
static void ShowSplits(Guest& g, RaceHud* hud, const LapRecord* lap) {
  static constexpr int32_t kSplitNodes[4] = {41, 49, 57, 65};
  uint32_t total = 0;
  for (uint32_t k = 0; k < 4; k++) {
    if (k < lap->count) {
      total = HudTimeAdd(g, total, ClampTime(g, lap->times[k]));
      SetSplitLapTime(hud, total, kSplitNodes[k]);
      continue;
    }
    for (int32_t j = 0; j < 7; j++) {
      SetPicture(Node(hud->splits_movie, -1, kSplitNodes[k] + j), 0);
    }
  }
}

// RaceHud::ShowLinkCounts (sub_82211848): two players' counts of entries of
// kinds 1 and 2 (the player's first) as rows of icons on movie 19.
static void ShowLinkCounts(RaceHud* hud) {
  RaceEntries* entries = &Race()->entries;
  int32_t ones = 0, twos = 0;
  for (int32_t i = 0; i < int32_t(entries->unknown_381792); i++) {
    const uint32_t kind = RaceEntriesAt(entries, i)->unknown_3924;
    if (kind == 1) {
      ones++;
    } else if (kind == 2) {
      twos++;
    }
  }
  if (hud->player != 0) {
    std::swap(ones, twos);
  }
  const uint32_t movie = hud->movie_636;
  MovieGroup* first = Group(movie, -1, 0);
  MovieGroup* second = Group(movie, -1, 1);
  for (int32_t i = 0; i < first->child_count; i++) {
    Node(movie, -1, first->first_child + i)->visible = ones > i ? 1 : 0;
  }
  for (int32_t i = 0; i < second->child_count; i++) {
    Node(movie, -1, second->first_child + i)->visible = twos > i ? 1 : 0;
  }
}

// A name converted to multibyte (WideCharToMultiByte, sub_82294168) into a
// 256-byte guest buffer.
static uint32_t ConvertName(Guest& g, uint32_t name, uint32_t buffer) {
  game::xapi::WideCharToMultiByte(g, 0u, name, -1, buffer, 256u, nullptr);
  return buffer;
}

// RaceHud::PlayerName (sub_822117D8): the signed-in profile's name.
static uint32_t PlayerName(Guest& g, uint32_t buffer) {
  const uint32_t profile = uint32_t(game::PlayersSignedInSlot(0));
  return ConvertName(g, AddressOf(Element<ProfileName>(kPlayerNames, profile)->name), buffer);
}

// RaceHud::LinkPlayerName (sub_82213268): the other console's player.
static uint32_t LinkPlayerName(Guest& g, uint32_t buffer) {
  const LinkPeer* record = At<LinkPeer>(kLinkPeerDefault);
  if (At<LinkMode>(kLinkMode)->other_listed == 1) {
    record = At<LinkPeer>(At<LinkPeers>(kLinkPeers)->begin);
  }
  return ConvertName(g, AddressOf(record->name), buffer);
}

namespace {

// Mode 0 (sub_82211C88): the racers' bars, names and the last racer's item.
void SetUpRacers(Guest& g, RaceHud* hud) {
  ShowItem(g, hud, -1);
  const uint32_t movie = hud->racers_movie;
  const int32_t count = hud->entry->unknown_0;
  hud->racer_count = count;
  MovieGroup* group = Group(movie, -1, 0);
  HideChildren(movie, group);
  const int32_t last = int32_t(hud->entry->parts[hud->racer_count - 1].unknown_4);
  if (last != -1) {
    Node(movie, -1, group->first_child + count - 2)->visible = 1;
    SetPicture(Node(movie, group->first_child + count - 2, 0), ItemPicture(last));
  }
  for (int32_t i = 1; i < 3; i++) {
    Node(movie, -1, i + 2)->visible = 1;
  }
  for (int32_t node = count + 1; node < 5; node++) {
    Node(movie, -1, node)->visible = 0;
  }
  for (int32_t i = 0; i < count; i++) {
    MovieGroup* racer = Group(movie, -1, i + 1);
    if (i == 0) {
      SetPlayerName(g, movie, racer->first_child + 5);
    } else {
      const int32_t id = int32_t(hud->entry->parts[i].unknown_4);
      if (id != -1) {
        SetText(g, movie, racer->first_child + 5, uint32_t(id) + kItemNames);
      }
    }
    ResetBar(&hud->bars[i], int32_t(hud->entry->parts[i].unknown_784));
  }
  for (int32_t i = 0; i < 4; i++) {
    Finish(g, movie, i);
  }
  hud->racers_running = 0;
}

// Mode 1 (sub_82210150): the timer's place animation, the last racer's item,
// the racers' names.
void SetUpTimer(Guest& g, RaceHud* hud) {
  const uint32_t movie = hud->timer_movie;
  const int32_t place = hud->entry->parts[0].place;
  const int32_t count = hud->entry->unknown_0;
  hud->timer_place = place;
  if (place >= 0) {
    for (int32_t i = 0; i < 5; i++) {
      FinishNamed(g, movie, i);
    }
    Node(movie, -1, 0)->visible = 1;
    PlayNamed(g, movie, hud->timer_place);
    LoopNamed(movie, hud->timer_place);
  } else {
    Node(movie, -1, 0)->visible = 0;
  }
  MovieGroup* group = Group(movie, -1, 3);
  for (int32_t i = 0; i < group->child_count; i++) {
    Node(movie, -1, group->first_child + i)->visible = 0;
  }
  const int32_t last = int32_t(hud->entry->parts[count - 1].unknown_4);
  if (last != -1) {
    Node(movie, -1, group->first_child + count - 2)->visible = 1;
    SetPicture(Node(movie, group->first_child + count - 2, 0), ItemPicture(last));
  }
  for (int32_t i = 1; i < 4; i++) {
    if (i < count + 1) {
      const int32_t id = int32_t(hud->entry->parts[i].unknown_4);
      if (id != -1) {
        SetText(g, movie, i + 26, uint32_t(id) + kItemNames);
      }
    } else {
      ClearText(g, movie, i + 26);
    }
  }
  SetPlayerName(g, movie, 26);
}

// Mode 2 (sub_822129F0): the course record's best lap (or a cleared one) as
// the splits to beat.
void SetUpSplits(Guest& g, RaceHud* hud) {
  Stages* stages = &Race()->stages;
  UiMovieFinishAll(g, MovieAt(hud->splits_movie));
  if (stages->course.unknown_48 != 0) {
    renderer::Memcpy(g, AddressOf(&hud->best_lap), AddressOf(&stages->course.block), 76u);  // memcpy
  } else {
    LapClear(g, &hud->best_lap);
  }
  SetSplitTime(hud, LapTotal(g, &hud->best_lap), 25);
  Node(hud->splits_movie, -1, 0)->alpha = 0.0f;
  ClearChildAlphas(hud->splits_movie, Group(hud->splits_movie, -1, 1));
  hud->split_lap = 0;
  hud->split_counting = 0;
}

// Mode 3 (sub_82213308): two players' bars and names.
void SetUpTwoBars(Guest& g, RaceHud* hud) {
  ShowItem(g, hud, -1);
  const uint32_t movie = hud->racers_movie;
  hud->racer_count = 2;
  HideChildren(movie, Group(movie, -1, 0));
  for (int32_t i = 1; i < 3; i++) {
    Node(movie, -1, i + 2)->visible = 1;
  }
  for (int32_t i = 1; i < 3; i++) {
    Node(movie, -1, i + 2)->visible = 0;
  }
  guest::StackFrame frame(g.ctx, 432);
  const uint32_t buffer = frame.Local(96);
  for (int32_t i = 0; i < 2; i++) {
    MovieGroup* racer = Group(movie, -1, i + 1);
    const uint32_t name = i == 0 ? PlayerName(g, buffer) : LinkPlayerName(g, buffer);
    UiMovieSetCharText(g, At<UiMovie>(movie), -1, racer->first_child + 5, name);
    uint32_t player = hud->player;
    if (i != 0) {
      player ^= 1;
    }
    ResetBar(&hud->bars[i], int32_t(hud->entry->parts[player].unknown_784));
  }
  ShowLinkCounts(hud);
  for (int32_t i = 0; i < 4; i++) {
    Finish(g, movie, i);
  }
  hud->racers_running = 0;
}

// Mode 4 (sub_82210340): the splits movie's nodes 3 and 21 hidden, 0 and 1's
// children faded out.
void SetUpMode4(RaceHud* hud) {
  const uint32_t movie = hud->splits_movie;
  Node(movie, -1, 3)->visible = 0;
  Node(movie, -1, 21)->visible = 0;
  Node(movie, -1, 0)->alpha = 0.0f;
  ClearChildAlphas(movie, Group(movie, -1, 1));
}

}  // namespace

void RaceHudSetMode(Guest& g, RaceHud* hud, uint32_t mode) {
  hud->mode = mode;
  switch (mode) {
    case RaceHud::kRacersPanel:
      SetUpRacers(g, hud);
      break;
    case RaceHud::kTimerPanel:
      SetUpTimer(g, hud);
      break;
    case RaceHud::kSplitsPanel:
      SetUpSplits(g, hud);
      break;
    case RaceHud::kTwoBarsPanel:
      SetUpTwoBars(g, hud);
      break;
    case RaceHud::kMode4:
      SetUpMode4(hud);
      break;
    default:
      break;
  }
}

// RaceHud::TickTimer (sub_82212AE0): the race clock, the distance left and
// the place animation.
static void TickTimer(Guest& g, RaceHud* hud) {
  SetTime(hud, RaceTimeFromTicks(int32_t(hud->entry->clock_ticks)));
  const float left = HudProgressLength() - hud->entry->parts[0].route_distance;
  SetDistance(hud, left * kDistanceScale);
  const uint32_t movie = hud->timer_movie;
  const int32_t place = hud->entry->parts[0].place;
  MovieNode* node = Node(movie, -1, 0);
  if (place < 0) {
    node->visible = 0;
    return;
  }
  node->visible = 1;
  if (hud->timer_place == place) {
    return;
  }
  for (int32_t i = 0; i < 5; i++) {
    FinishNamed(g, movie, i);
  }
  PlayNamed(g, movie, place);
  LoopNamed(movie, place);
  hud->timer_place = place;
}

// RaceHud::TickSplits (sub_82212BD0): the clock, this lap's splits, and when
// a lap's count changes the time against the best (ahead or behind) shown for
// 60 ticks.
static void TickSplits(Guest& g, RaceHud* hud) {
  guest::StackFrame frame(g.ctx, 1136);
  SetSplitTime(hud, RaceTimeFromTicks(int32_t(hud->entry->clock_ticks)), 33);
  RaceEntryPart* result = &hud->entry->parts[0];
  ShowSplits(g, hud, &result->laps[result->lap]);
  // The original copies the entry's result to its frame and reads it there.
  const uint32_t copy = frame.Local(96);
  renderer::Memcpy(g, copy, AddressOf(&hud->entry->parts[0]), 972u);  // memcpy
  const RaceEntryPart& part = *At<RaceEntryPart>(copy);
  Stages* stages = &Race()->stages;
  if (hud->split_counting == 1) {
    hud->split_ticks = hud->split_ticks - 1;
    if (hud->split_ticks == 0) {
      hud->split_counting = 0;
      PlayNamed(g, hud->splits_movie, hud->split_behind != 0 ? 3 : 1);
    }
  }
  const uint32_t count = part.laps[part.lap].count;
  if (hud->split_lap == count) {
    return;
  }
  uint32_t mine = 0;
  uint32_t best = 0;
  for (int32_t i = 0; i <= int32_t(hud->split_lap); i++) {
    mine = HudTimeAdd(g, mine, ClampTime(g, part.laps[part.lap].times[i]));
  }
  if (stages->course.unknown_48 != 0) {
    for (int32_t i = 0; i <= int32_t(hud->split_lap); i++) {
      best = HudTimeAdd(g, best, ClampTime(g, hud->best_lap.times[i]));
    }
  } else {
    best = kTimeLimit;
  }
  const uint32_t gap = HudTimeSub(g, mine, best);
  SetSplitTime(hud, gap, 9);
  hud->split_ticks = 60;
  FinishNamed(g, hud->splits_movie, 0);
  FinishNamed(g, hud->splits_movie, 2);
  const uint32_t behind = gap >> 31;
  PlayNamed(g, hud->splits_movie, behind != 0 ? 2 : 0);
  hud->split_behind = behind;
  hud->split_lap = count;
  hud->split_counting = 1;
}

// RaceHud::TickRacers (sub_82212F50)
static void TickRacers(Guest& g, RaceHud* hud) {
  hud->racers_running = 0;
  for (int32_t i = 0; i < hud->racer_count; i++) {
    UpdateRacerBar(g, hud, i, i);
  }
}

// Mode 3's tick (sub_82212E00): the player's bar and the other's.
static void TickTwoBars(Guest& g, RaceHud* hud) {
  const int32_t other = int32_t(hud->player ^ 1);
  UpdateRacerBar(g, hud, 0, int32_t(hud->player));
  UpdateRacerBar(g, hud, 1, other);
}

// Mode 4's tick (sub_82212E50): the clock and this lap's splits.
static void TickMode4(Guest& g, RaceHud* hud) {
  SetSplitTime(hud, RaceTimeFromTicks(int32_t(hud->entry->clock_ticks)), 33);
  RaceEntryPart* result = &hud->entry->parts[0];
  ShowSplits(g, hud, &result->laps[result->lap]);
}

// RaceHud::UpdateRecordingFull (sub_82210BE8): `has_room` 0 shows the input
// recording's full notice once; 1 hides it.
static void UpdateRecordingFull(Guest& g, RaceHud* hud, uint32_t has_room) {
  if (has_room == 0) {
    if (hud->recording_full != 0) {
      return;
    }
    hud->recording_full = 1;
    FinishNamed(g, hud->dashboard_movie, 6);
    PlayNamed(g, hud->dashboard_movie, 6);
  } else if (has_room == 1) {
    hud->recording_full = 0;
    Node(hud->dashboard_movie, -1, 5)->alpha = 0.0f;
  }
}

void RaceHudTickPanel(Guest& g, RaceHud* hud) {
  guest::StackFrame frame(g.ctx, 96);  // As the original's (callees' frames as theirs).
  switch (hud->mode) {
    case RaceHud::kRacersPanel:
      TickRacers(g, hud);
      break;
    case RaceHud::kTimerPanel:
      TickTimer(g, hud);
      break;
    case RaceHud::kSplitsPanel:
      TickSplits(g, hud);
      break;
    case RaceHud::kTwoBarsPanel:
      TickTwoBars(g, hud);
      break;
    case RaceHud::kMode4:
      TickMode4(g, hud);
      break;
    default:
      break;
  }
  UpdateRecordingFull(g, hud, game::RecordingHasRoom(0u) ? 1 : 0);  // InputRecording::HasRoom
}

// The dashboard from the player's car: speed, extra gauges, gear, needles,
// nitrous, node 13, then the signs.
void RaceHudTick(Guest& g, RaceHud* hud, uint32_t highlight) {
  Vehicle* vehicle = hud->vehicle;
  SetSpeed(hud, uint32_t(TruncateToInt32(SpeedKmh(g, vehicle))));
  const VehicleTrackState& state = vehicle->track_state;
  UpdateExtraGauges(hud->dashboard_movie, 0, hud->gauge_slots, state.power, uint32_t(TruncateToInt32(state.oil_temperature)),
                    uint32_t(TruncateToInt32(state.water_temperature)));
  SetGear(Node(hud->dashboard_movie, -1, 11), vehicle->dynamics.gear);
  SetTach(hud, TachRpm(g, vehicle));
  SetNitrous(hud, vehicle->dynamics.nitrous_left);
  SetBoost(hud, vehicle->dynamics.boost);
  const uint32_t shown = vehicle->car->unknown_3892;
  Node(hud->dashboard_movie, -1, 13)->visible = shown;
  UpdateSigns(g, hud, highlight);
}

// RaceHud::UpdateView (sub_822108F0): the camera view picks the dashboard
// (node 0) and the mirror (node 4) when the mirror option is on.
void RaceHudUpdateView(RaceHud* hud) {
  hud->view = HudCameraView();
  MovieNode* dashboard = Node(hud->dashboard_movie, -1, 0);
  MovieNode* mirror = Node(hud->dashboard_movie, -1, 4);
  const uint32_t view = hud->view;
  if (hud->show_mirror != 0) {
    if (view == 0) {
      dashboard->visible = 1;
      mirror->visible = 0;
      hud->mirror_shown = 0;
    } else if (view == 1) {
      dashboard->visible = 0;
      mirror->visible = 1;
      hud->mirror_shown = 1;
    } else if (view == 2) {
      dashboard->visible = 1;
      mirror->visible = 1;
      hud->mirror_shown = 1;
    }
    return;
  }
  hud->mirror_shown = 0;
  mirror->visible = 0;
  if (view == 0 || view == 2) {
    dashboard->visible = 1;
  } else if (view == 1) {
    dashboard->visible = 0;
  }
}

// RaceHud::UpdateWarning (sub_822109D8): the wrong way warning follows the car.
void RaceHudUpdateWarning(Guest& g, RaceHud* hud) {
  const uint32_t wrong_way = hud->vehicle->track_state.wrong_way;
  if (wrong_way == 0) {
    if (hud->warning != 0) {
      Finish(g, hud->warning_movie, 0);
      hud->warning = 0;
    }
    return;
  }
  if (hud->warning != 0) {
    return;
  }
  Finish(g, hud->warning_movie, 0);
  Play(g, hud->warning_movie, 0);
  Loop(g, hud->warning_movie, 0);
  hud->warning = 1;
}

// --- The alternate HUD (movie 22)

namespace {

constexpr int32_t kAltHudMovie = 22;
constexpr int32_t kAltGauges = 7;  // The gauges' sub-scene.
constexpr uint32_t kAltTachCurves = 0x8200F9E0;  // Three 112-byte curves.
constexpr uint32_t kAltBoostCurve = 0x8200FB30;
constexpr float kPowerClass1 = 1.3f;    // 0x820029D0
constexpr float kPowerClass2 = 1.6f;    // 0x82002C20
constexpr float kInputScale = 3.0518509447574615e-05f;  // 0x82002BB4: 1 / 32,767
constexpr float kSteeringScale = -140.0f;  // 0x82010020
constexpr int32_t kSteeringCenter = 188;
constexpr uint32_t kPadButtons = 0x826AA860;  // 8 bytes a pad: its object and a flag.
constexpr uint32_t kPadOfPlayer = 0x826AA884;  // A pad per player.
constexpr uint32_t kButtonX = 160;

constexpr uint32_t kPadPressedSlot = 10;

uint32_t AltMovie() { return MovieById(kAltHudMovie); }

}  // namespace

// MenuList::Release (sub_82209958): its enabled flags freed.
void game::ReleaseMenuList(Guest& g, MenuList* list) {
  if (list->enabled == 0) {
    return;
  }
  memory::FreeVirtual(g, list->enabled, 0u, kMemRelease);  // VirtualFree
  list->enabled = 0;
}

namespace {

// MenuList::PressedX (sub_82209C98): the list's player pressed X while the
// list isn't busy.
bool MenuListPressedX(Guest& g, MenuList* list) {
  const uint32_t player = uint32_t(list->unknown_60);
  const uint32_t pad_index = *Element<u32_be>(kPadOfPlayer, player);
  ActionMapperEntry* slot = Element<ActionMapperEntry>(kPadButtons, pad_index);
  if (slot->disabled == 1) {
    return false;
  }
  // A missing pad object reads address 0 as the original does.
  const uint32_t vtable = *reinterpret_cast<u32_be*>(guest::Host(slot->mapper.address));
  const uint32_t pressed = *reinterpret_cast<u32_be*>(guest::Host(vtable + 4 * kPadPressedSlot));
  if ((g.CallAddress(pressed, uint32_t(slot->mapper.address), kButtonX) & 0xFF) == 0) {
    return false;
  }
  return list->unknown_24[0] == 0;
}

// AltHud::PowerClass (sub_82213568): 0, 1 or 2 by the car's power against
// its spec's (under 1.3 times, under 1.6 times, more). The car data is built
// on the guest stack for the recompiled callees.
uint32_t PowerClass(Guest& g, uint32_t record) {
  guest::StackFrame frame(g.ctx, 3040);
  const uint32_t spec = AddressOf(game::CarSpecSheet(At<game::Car>(record)));  // Car::Spec
  CarDataConstruct(g, At<CarData>(frame.Local(1152)));             // CarData::CarData
  game::SetUpCarData(g, At<game::CarData>(frame.Local(1152)), At<game::Car>(record));  // CarData::FromRecord
  PowerCurveForEngine(g, At<PowerCurve>(frame.Local(80)),
                      At<guest::f32_be>(frame.Local(2420)));  // PowerCurve::Build
  const float stock = At<f32_be>(spec)[3];
  const float power = *At<f32_be>(frame.Local(1136));
  if (power < stock * kPowerClass1) {
    return 0;
  }
  return power < stock * kPowerClass2 ? 1 : 2;
}

// AltHud::SetUpGauges (sub_82214958): the tachometer by the car and its power
// class, the boost curve; both at 0.
void AltSetUpGauges(Guest& g, AltHudSlot* slot) {
  guest::StackFrame frame(g.ctx, 496);
  const uint32_t movie = AltMovie();
  RacerRecord* record = &Race()->racers.records[slot->hud->player];
  const uint32_t car_id = record->car.car_id;
  const uint32_t kind = PowerClass(g, AddressOf(record));
  const TachFaces* faces = &tables::kAltTachFaces[car_id];
  const uint32_t face = faces->faces[kind];
  CopyTachCurve(g, frame.Local(96), kAltTachCurves, &slot->hud->tach_curve, faces->curve);
  HudCurveEval(&slot->hud->tach_curve, 0.0f);
  SetPicture(Node(movie, kAltGauges, 8), face);
  renderer::Memcpy(g, AddressOf(&slot->hud->boost_curve), kAltBoostCurve, 112u);  // memcpy
  HudCurveEval(&slot->hud->boost_curve, 0.0f);
}

// AltHud::SetUpExtraGauges (sub_822155A8)
void AltSetUpExtraGauges(AltHudSlot* slot) {
  const uint32_t movie = AltMovie();
  const uint32_t has_float = AssignGauges(slot->hud->vehicle, slot->hud->gauge_slots);
  for (int32_t i = 0; i < RaceHud::kGaugeSlots; i++) {
    ShowGauge(movie, kAltGauges, i, uint32_t(slot->hud->gauge_slots[i]) < 3 ? 1 : 0);
  }
  Node(movie, kAltGauges, 1)->visible = has_float;
}

// AltHud::SetSpeed and SetBigSpeed (sub_82214B18, sub_82214C00): up to 999
// on group 21 or 4.
void AltSetSpeed(uint32_t speed, int32_t group) {
  speed = ShownSpeed(speed);
  const uint32_t movie = AltMovie();
  if (speed > 999) {
    return;
  }
  SetDigits(movie, -1, Group(movie, -1, group), int32_t(speed));
}

// AltHud::SetNitrous (sub_822152B8): node 30 scaled; it is never shown here.
void AltSetNitrous(AltHudSlot* slot, float value) {
  MovieNode* node = Node(AltMovie(), -1, 30);
  AltHud* hud = slot->hud;
  hud->nitrous = value;
  if (!(value > hud->nitrous_empty)) {
    node->visible = 0;
    return;
  }
  node->scale_x = hud->nitrous / (hud->nitrous_full - hud->nitrous_empty);
}

// AltHud::SetSteering (sub_82215400): node 15 placed by the wheel.
void AltSetSteering(float steering) {
  const float x = float(kSteeringCenter - TruncateToInt32(-steering * kSteeringScale));
  Node(AltMovie(), -1, 15)->x = x;
}

}  // namespace

void AltHudRunMovie(Guest& g) { Run(g, AltMovie(), 0); }

// AltHud::ShowPanels (sub_82214A90): node 3 by the toggle, node 2 hidden.
void AltHudShowPanels(AltHudSlot* slot) {
  const uint32_t movie = AltMovie();
  Node(movie, -1, 3)->visible = slot->hud->shown;
  Node(movie, -1, 2)->visible = 0;
}

void AltHudSetUp(Guest& g, AltHudSlot* slot, int32_t player) {
  guest::StackFrame frame(g.ctx, 96);  // As the original's (callees' frames as theirs).
  slot->hud->player = player;
  slot->hud->vehicle = VehicleGet(uint32_t(player));
  AltSetUpGauges(g, slot);
  AltSetUpExtraGauges(slot);
  AltHudShowPanels(slot);
}

// AltHud::ToggleView (sub_82215490): the big speed alone, or the panels.
void AltHudToggleView(Guest& g, AltHudSlot* slot) {
  const uint32_t movie = AltMovie();
  AltHud* hud = slot->hud;
  hud->view = hud->view == 0 ? 1 : 0;
  if (slot->hud->view != 0) {
    Vehicle* vehicle = slot->hud->vehicle;
    Node(movie, -1, 1)->visible = 0;
    Node(movie, -1, 3)->visible = 0;
    Node(movie, -1, 2)->visible = 1;
    AltSetSpeed(uint32_t(TruncateToInt32(SpeedKmh(g, vehicle))), 4);
    return;
  }
  Node(movie, -1, 1)->visible = 1;
  Node(movie, -1, 3)->visible = slot->hud->shown;
  Node(movie, -1, 2)->visible = 0;
}

// AltHud::Tick (sub_822157D0): X toggles the panels; the gauges from the car
// and the pads' pedals and wheel from its input.
bool AltHudTick(Guest& g, AltHudSlot* slot) {
  if (MenuListPressedX(g, slot->menu)) {
    const uint32_t movie = AltMovie();
    slot->hud->shown = slot->hud->shown ^ 1;
    Node(movie, -1, 3)->visible = slot->hud->shown;
  }
  AltHud* hud = slot->hud;
  Vehicle* vehicle = hud->vehicle;
  const CarInput* input = At<CarInput>(*Element<u32_be>(kCarInputs, uint32_t(hud->player) & 0xFF));
  AltSetSpeed(uint32_t(TruncateToInt32(SpeedKmh(g, vehicle))), 21);
  const VehicleTrackState& state = vehicle->track_state;
  UpdateExtraGauges(AltMovie(), kAltGauges, slot->hud->gauge_slots, state.power,
                    uint32_t(TruncateToInt32(state.oil_temperature)),
                    uint32_t(TruncateToInt32(state.water_temperature)));
  SetGear(Node(AltMovie(), -1, 23), vehicle->dynamics.gear);
  HudCurveEval(&slot->hud->tach_curve, TachRpm(g, vehicle));
  Node(AltMovie(), kAltGauges, 7)->rotation = slot->hud->tach_curve.output + kNeedleOffset;
  AltSetNitrous(slot, vehicle->dynamics.nitrous_left);
  HudCurveEval(&slot->hud->boost_curve, vehicle->dynamics.boost);
  Node(AltMovie(), kAltGauges, 5)->rotation = slot->hud->boost_curve.output;
  const uint32_t shown = vehicle->car->unknown_3892;
  Node(AltMovie(), -1, 25)->visible = shown;
  Node(AltMovie(), -1, 16)->scale_x = float(int16_t(input->throttle)) * kInputScale;
  Node(AltMovie(), -1, 17)->scale_x = float(int16_t(input->brake)) * kInputScale;
  AltSetSteering(float(int16_t(input->steering)) * kInputScale);
  return false;
}

void AltHudDestroy(Guest& g, AltHudSlot* slot) {
  ReleaseMenuList(g, reinterpret_cast<MenuList*>(guest::Host(slot->menu.address)));
  memory::OperatorDelete(g, slot->hud);  // operator delete
  MenuList* menu = slot->menu;
  if (menu == nullptr) {
    return;
  }
  ReleaseMenuList(g, menu);
  memory::OperatorDelete(g, menu);  // operator delete
}

// RaceScreens::MakeAltHud (sub_82214818): the HUD cleared, its menu list
// toggling it.
void MakeAltHud(Guest& g, AltHudSlot* slot) {
  const uint32_t hud = memory::OperatorNew(g, 264u);  // operator new
  if (hud != 0) {
    game::crt::FillMemory(hud, 0u, 264u);  // memset
  }
  slot->hud.address = hud;
  const uint32_t menu = memory::OperatorNew(g, 72u);  // operator new
  if (menu != 0) {
    At<MenuList>(menu)->enabled = 0;
    At<MenuList>(menu)->unknown_60 = 0;
  }
  slot->menu.address = menu;
  // MenuList::Init: one entry, one shown, text ids 154, 153, 155, 156, 159
  // and 158, on the original's frame.
  guest::StackFrame frame(g.ctx, 128);
  InitMenuList(g, At<MenuList>(menu), 1u, 1u, 0u, {154u, 153u, 155u, 156u, 159, 158});
  AltHud* made = reinterpret_cast<AltHud*>(guest::Host(slot->hud.address));
  made->shown = 0;
  made->view = 0;
}

// --- The split screen's HUD (movies 15 and 16)

static void SplitSetTime(int32_t player, uint32_t time) {
  if ((time & 0x7FFF0000) > 0x003B0000) {
    time = (time & 0x80000000) | (kTimeLimit & 0x7FFFFFFF);
  }
  SetTimeDigits(MovieById(15), time, kTimeNodes2[player], 1, false);
}
static void SplitSetDistance(int32_t player, double distance) {
  DistanceDigits(MovieById(15), kDistanceNodes2[player], distance);
}

namespace {

constexpr int32_t kSplitMovie = 15;
constexpr int32_t kSplitCountdownMovie = 16;
constexpr uint32_t kSplitTachCurves = 0x8200F408;  // Three 112-byte curves.
constexpr int32_t kPlayerScenes[2] = {2, 3};     // Each player's dashboard sub-scene.
constexpr int32_t kBarNodes[2] = {7, 8};         // Each player's bar group.
constexpr int32_t kPlaceNodes[2] = {11, 14};
constexpr int32_t kPlaceAnimations[2] = {2, 4};  // + the place.
constexpr uint32_t kCountdownSound = 8;  // At frames 60, 120 and 180.
constexpr uint32_t kGoSound = 9;         // At frame 240.

uint32_t SplitMovie() { return MovieById(kSplitMovie); }

// SplitHud::SetUpBars (sub_82213838): both players' bars from their values.
void SplitSetUpBars(Guest& g, SplitHud* hud) {
  const uint32_t movie = SplitMovie();
  Node(movie, -1, 1)->visible = 1;
  for (int32_t i = 0; i < 2; i++) {
    ResetBar(&hud->bars[i], int32_t(hud->entry->parts[i].unknown_784));
  }
  FinishNamed(g, movie, 0);
  FinishNamed(g, movie, 1);
}

// SplitHud::SetPlace (sub_822144F0): a player's place animation, hidden for -1.
void SplitSetPlace(Guest& g, SplitHud* hud, int32_t player, int32_t place) {
  const uint32_t movie = SplitMovie();
  MovieNode* node = Node(movie, -1, kPlaceNodes[player]);
  if (place < 0) {
    node->visible = 0;
    return;
  }
  node->visible = 1;
  if (hud->places[player] == place) {
    return;
  }
  const int32_t base = kPlaceAnimations[player];
  for (int32_t i = 0; i < 2; i++) {
    FinishNamed(g, movie, base + i);
  }
  PlayNamed(g, movie, base + place);
  LoopNamed(movie, base + place);
  hud->places[player] = place;
}

// SplitHud::SetUpPlaces (sub_82213930)
void SplitSetUpPlaces(Guest& g, SplitHud* hud) {
  const uint32_t movie = SplitMovie();
  Node(movie, -1, 0)->visible = 1;
  for (int32_t i = 0; i < 2; i++) {
    const int32_t place = hud->entry->parts[i].place;
    hud->places[i] = place;
    MovieNode* node = Node(movie, -1, kPlaceNodes[i]);
    if (place < 0) {
      node->visible = 0;
      continue;
    }
    node->visible = 1;
    const int32_t base = kPlaceAnimations[i];
    for (int32_t k = 0; k < 2; k++) {
      FinishNamed(g, movie, base + k);
    }
    PlayNamed(g, movie, base + hud->places[i]);
    LoopNamed(movie, base + hud->places[i]);
  }
}

// SplitHud::SetSpeed, SetGear, SetTach, SetNitrous and ShowNode6
// (sub_82213C40, sub_82213DE0, sub_82213D48, sub_82213F00, sub_82213E88).
void SplitSetSpeed(int32_t player, uint32_t speed) {
  speed = ShownSpeed(speed);
  const uint32_t movie = SplitMovie();
  if (speed > 999) {
    return;
  }
  const int32_t scene = kPlayerScenes[player];
  SetDigits(movie, scene, Group(movie, scene, 2), int32_t(speed));
}
void SplitSetTach(SplitHud* hud, int32_t player, float value) {
  HudCurve* curve = &hud->players[player].tach_curve;
  HudCurveEval(curve, value);
  Node(SplitMovie(), kPlayerScenes[player], 7)->rotation = curve->output + kNeedleOffset;
}
void SplitSetNitrous(SplitHud* hud, int32_t player, float value) {
  MovieNode* node = Node(SplitMovie(), kPlayerScenes[player], 13);
  SplitHudPlayer* p = &hud->players[player];
  p->nitrous = value;
  if (!(value > p->nitrous_empty)) {
    node->visible = 0;
    return;
  }
  node->scale_x = value / (p->nitrous_full - p->nitrous_empty);
}

// SplitHud::UpdateBar (sub_82213FB8): a player's bar stepped toward its
// value and its four nodes shown and scaled.
void SplitUpdateBar(Guest& g, SplitHud* hud, int32_t player, int32_t target) {
  const uint32_t movie = SplitMovie();
  HudBar* bar = &hud->bars[player];
  bar->low_playing = 0;
  if (bar->trail_shown == 0 && RaceHudTouching(g, uint32_t(player))) {
    HudBarSnap(bar);
  }
  HudBarStep(bar, target);
  MovieGroup* group = Group(movie, -1, kBarNodes[player]);
  MovieNode* value_node = Node(movie, -1, group->first_child + 2);
  MovieNode* full_node = Node(movie, -1, group->first_child + 4);
  MovieNode* trail_node = Node(movie, -1, group->first_child + 3);
  MovieNode* low_node = Node(movie, -1, group->first_child + 5);
  const float bar_target = bar->target;
  if (!(bar_target > bar->min)) {
    value_node->visible = 0;
    full_node->visible = 0;
    low_node->visible = 0;
    if (bar->low_playing != 0) {
      FinishNamed(g, movie, player);
    }
  } else if (!(double(bar_target) > double(bar->max) * kLowFraction)) {
    value_node->visible = 0;
    full_node->visible = 0;
    low_node->visible = 1;
    bar->low_playing = 1;
  } else {
    value_node->visible = bar->rising != 0 ? 0 : 1;
    full_node->visible = 1;
    low_node->visible = 0;
  }
  trail_node->visible = bar->trail_shown == 1 ? 1 : 0;
  full_node->scale_x = bar->value / (bar->max - bar->min);
  value_node->scale_x = bar->value / (bar->max - bar->min);
  trail_node->scale_x = (bar->trail - bar->value) / (bar->max - bar->min);
  low_node->scale_x = bar->value / (bar->max - bar->min);
  const float trail_share = bar->trail / (bar->max - bar->min);
  trail_node->x = Fused(1.0f - trail_share, kBarWidth, value_node->x);
}

// SplitHud::TickBars (sub_822146D8)
void SplitTickBars(Guest& g, SplitHud* hud) {
  for (int32_t i = 0; i < 2; i++) {
    SplitUpdateBar(g, hud, i, int32_t(hud->entry->parts[i].unknown_784));
  }
}

// SplitHud::TickTimer (sub_82214720): the clock, each player's distance
// left and place.
void SplitTickTimer(Guest& g, SplitHud* hud) {
  const uint32_t time = RaceTimeFromTicks(int32_t(hud->entry->clock_ticks));
  for (int32_t i = 0; i < 2; i++) {
    SplitSetTime(i, time);
  }
  const float length = HudProgressLength();
  for (int32_t i = 0; i < 2; i++) {
    const float left = length - hud->entry->parts[i].route_distance;
    SplitSetDistance(i, left * kDistanceScale);
  }
  for (int32_t i = 0; i < 2; i++) {
    SplitSetPlace(g, hud, i, hud->entry->parts[i].place);
  }
}

}  // namespace

void SplitHudReset(SplitHud* /*hud*/) {
  const uint32_t movie = SplitMovie();
  Node(movie, -1, 0)->visible = 0;
  Node(movie, -1, 1)->visible = 0;
}

// The player's tachometer by the car and its power class.
void SplitHudSetUpGauges(Guest& g, SplitHud* hud, int32_t player, RacerRecord* record) {
  guest::StackFrame frame(g.ctx, 496);
  const uint32_t movie = SplitMovie();
  const uint32_t car_id = record->car.car_id;
  const uint32_t kind = PowerClass(g, AddressOf(record));
  const TachFaces* faces = &tables::kSplitTachFaces[car_id];
  const uint32_t face = faces->faces[kind];
  HudCurve* curve = &hud->players[player].tach_curve;
  CopyTachCurve(g, frame.Local(96), kSplitTachCurves, curve, faces->curve);
  HudCurveEval(curve, 0.0f);
  SetPicture(Node(movie, kPlayerScenes[player], 8), face);
}

void SplitHudResetNitrous(SplitHud* hud, int32_t player, int32_t full) {
  SplitHudPlayer* p = &hud->players[player];
  p->nitrous_empty = 0.0f;
  p->nitrous_full = float(full);
  p->nitrous = float(full);
}

void SplitHudSetMode(Guest& g, SplitHud* hud, uint32_t mode) {
  hud->mode = mode;
  if (mode == SplitHud::kBars) {
    SplitSetUpBars(g, hud);
  } else if (mode == SplitHud::kTimer) {
    SplitSetUpPlaces(g, hud);
  }
}

void SplitHudFinish(SplitHud* hud) {
  if (hud->mode == SplitHud::kBars) {
    Node(SplitMovie(), -1, 1)->visible = 0;
  } else if (hud->mode == SplitHud::kTimer) {
    Node(SplitMovie(), -1, 0)->visible = 0;
  }
}

void SplitHudStartCountdown(Guest& g, SplitHud* hud) {
  hud->counting_down = 1;
  PlayNamed(g, MovieById(kSplitCountdownMovie), 0);
}

void SplitHudStopCountdown(Guest& g, SplitHud* hud) {
  hud->counting_down = 0;
  FinishNamed(g, MovieById(kSplitCountdownMovie), 0);
}

// Both players' dashboards from their cars.
void SplitHudTick(Guest& g, SplitHud* hud) {
  for (int32_t i = 0; i < 2; i++) {
    Vehicle* vehicle = VehicleGet(uint32_t(i));
    SplitSetSpeed(i, uint32_t(TruncateToInt32(SpeedKmh(g, vehicle))));
    SetGear(Node(SplitMovie(), kPlayerScenes[i], 4), vehicle->dynamics.gear);
    SplitSetTach(hud, i, TachRpm(g, vehicle));
    SplitSetNitrous(hud, i, vehicle->dynamics.nitrous_left);
    const uint32_t shown = vehicle->car->unknown_3892;
    Node(SplitMovie(), kPlayerScenes[i], 6)->visible = shown;
  }
}

void SplitHudTickPanel(Guest& g, SplitHud* hud) {
  if (hud->mode == SplitHud::kBars) {
    SplitTickBars(g, hud);
  } else if (hud->mode == SplitHud::kTimer) {
    SplitTickTimer(g, hud);
  }
}

void SplitHudRun(Guest& g, uint32_t draw_only) { Run(g, SplitMovie(), draw_only); }

// The countdown movie: its sounds by the animation's frame.
void SplitHudRunCountdown(Guest& g, SplitHud* hud, uint32_t draw_only) {
  const uint32_t movie = MovieById(kSplitCountdownMovie);
  hud->counting_down = UiMovieRun(g, At<UiMovie>(movie), draw_only);
  g.ctx.f1.f64 = UiMovieNamedAnimationTime(At<UiMovie>(movie), 0u);  // UiMovie::NamedAnimationTime
  const int32_t frame = TruncateToInt32(g.ctx.f1.f64);
  if (frame == 60 || frame == 120 || frame == 180) {
    PlaySound(g, kCountdownSound);
  } else if (frame == 240) {
    PlaySound(g, kGoSound);
  }
}

// --- The holder

namespace {

// RaceScreens::MovieMask (sub_8220F970): the race movies a play mode loads.
uint32_t MovieMask(uint32_t kind) {
  static constexpr uint32_t kMasks[11] = {0x404E5F, 0x406A5F, 0x405A9F, 0x401F,
                                          0x41C320, 0x41C320, 0x72591F, 0x484F1F,
                                          0x40000,  0x404010, 0x7FFFFF};
  return kind > 10 ? 0 : kMasks[kind];
}

// RaceScreens::Init (sub_8220FB28)
void InitScreens(Guest& g, RaceScreens* screens, uint32_t kind) {
  ResetUiMovies(g);  // UiMovies::Begin
  game::StringsLoad(g, At<game::StringTable>(Global(kStringTable)), kRaceStrings);  // Strings::Load
  const uint32_t mask = MovieMask(kind);
  for (int i = 0; i < kRaceMovies; i++) {
    if ((mask >> i) & 1) {
      UiMoviesOpen(g, uint32_t(i), *Element<u32_be>(kMovieAssets, i));
    }
  }
  screens->pause_menu = Global(kPauseMenu);
  screens->split_pause_menu = Global(kSplitPauseMenu);
  screens->after_race_menu = Global(kAfterRaceMenu);
  screens->career_results = Global(kCareerResults);
  screens->race_results = Global(kRaceResults);
  screens->split_results = Global(kSplitResults);
  screens->system_link_menu = Global(kSystemLinkMenu);
  RaceHudInit(g, &screens->hud);
  MakeAltHud(g, &screens->alt_hud);
  screens->flags = 0;
}

// RaceScreens::~RaceScreens (sub_8220F920)
void DestructScreens(Guest& g, RaceScreens* screens) {
  RaceHudTearDown(g, &screens->hud);
  AltHudDestroy(g, &screens->alt_hud);
  game::StringsRelease(g, At<game::StringTable>(Global(kStringTable)), kRaceStrings);  // Strings::Release
  UiMoviesDeleteAll(g);  // UiMovies::End
}

}  // namespace

// RaceScreens::Create (sub_8220FCC8): the holder and the other in-race screens.
void RaceScreensCreate(Guest& g, uint32_t kind) {
  Global(kRaceScreens) = memory::AllocateVirtual(g, 0u, 1040u, kMemCommit, kPageReadWrite);  // VirtualAlloc
  game::PauseMenuCreate(g);  // PauseMenu::Create
  game::SplitPauseCreate(g);
  AfterRaceMenuCreate(g);
  game::CareerResultsCreate(g);
  game::RaceResultsCreate(g);
  game::SplitResultsCreate(g);
  RaceDialogCreate(g);
  game::Kind6MenuCreate(g);
  InitScreens(g, At<RaceScreens>(Global(kRaceScreens)), kind);
}

// RaceScreens::Destroy (sub_8220FAA0)
void RaceScreensDestroy(Guest& g) {
  game::PauseMenuDestroy(g);  // PauseMenu::Destroy
  game::SplitPauseDestroy(g);
  AfterRaceMenuDestroy(g);
  game::CareerResultsDestroy(g);
  game::RaceResultsDestroy(g);
  game::SplitResultsDestroy(g);
  RaceDialogDestroy(g);
  game::Kind6MenuDestroy(g);
  // Its own teardown runs on address 0 too, as the original's does.
  DestructScreens(g, reinterpret_cast<RaceScreens*>(guest::Host(Global(kRaceScreens))));
  if (Global(kRaceScreens) == 0) {
    game::xapi::OutputDebugText(g, kFinalizeError);  // OutputDebugStringA
    return;
  }
  memory::FreeVirtual(g, Global(kRaceScreens), 0u, kMemRelease);  // VirtualFree
  Global(kRaceScreens) = 0;
}

}  // namespace game

using namespace game;

#define SBX_RACE_HUD_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

namespace {
RaceHud* HudArg(PPCContext& ctx) { return guest::At<RaceHud>(ctx.r3.u32); }
}  // namespace

// --- Adapters: r3 the HUD unless said.

extern "C" GUEST_FUNC(sub_8220FEA0) {
  SBX_RACE_HUD_FALLBACK(sub_8220FEA0)
  HudCurveEval(guest::At<HudCurve>(ctx.r3.u32), float(ctx.f1.f64));
}

// HudBar::Step: r4 the target.
extern "C" GUEST_FUNC(sub_8220FD40) {
  SBX_RACE_HUD_FALLBACK(sub_8220FD40)
  HudBarStep(guest::At<HudBar>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8220FE88) {
  SBX_RACE_HUD_FALLBACK(sub_8220FE88)
  HudBarSnap(guest::At<HudBar>(ctx.r3.u32));
}

// PowInt: f1 to the integer power r4.
extern "C" GUEST_FUNC(sub_822119A8) {
  SBX_RACE_HUD_FALLBACK(sub_822119A8)
  ctx.f1.f64 = PowInt(ctx.f1.f64, ctx.r4.s32);
}

// RaceHud::Touching: r4 the player.
extern "C" GUEST_FUNC(sub_82213608) {
  SBX_RACE_HUD_FALLBACK(sub_82213608)
  ctx.r3.u64 = RaceHudTouching(g, ctx.r4.u32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82212FB8) {
  SBX_RACE_HUD_FALLBACK(sub_82212FB8)
  RaceHudInit(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_8220FF48) {
  SBX_RACE_HUD_FALLBACK(sub_8220FF48)
  RaceHudReset(HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210418) {
  SBX_RACE_HUD_FALLBACK(sub_82210418)
  RaceHudSetPlayer(g, HudArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82210028) {
  SBX_RACE_HUD_FALLBACK(sub_82210028)
  RaceHudClearWarning(HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822119F8) {
  SBX_RACE_HUD_FALLBACK(sub_822119F8)
  RaceHudSetUpGauges(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822103F0) {
  SBX_RACE_HUD_FALLBACK(sub_822103F0)
  RaceHudResetNitrous(HudArg(ctx));
}

// RaceHud::ShowGauge: r4 the slot, r5 shown.
extern "C" GUEST_FUNC(sub_82210A90) {
  SBX_RACE_HUD_FALLBACK(sub_82210A90)
  ShowGauge(HudArg(ctx)->dashboard_movie, 0, ctx.r4.s32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82211B18) {
  SBX_RACE_HUD_FALLBACK(sub_82211B18)
  RaceHudSetUpExtraGauges(HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82211318) {
  SBX_RACE_HUD_FALLBACK(sub_82211318)
  RaceHudSetUpMirror(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822104F0) {
  SBX_RACE_HUD_FALLBACK(sub_822104F0)
  RaceHudApplyOptions(HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210038) {
  SBX_RACE_HUD_FALLBACK(sub_82210038)
  RaceHudSetUpSigns(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82211F08) {
  SBX_RACE_HUD_FALLBACK(sub_82211F08)
  RaceHudTearDown(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_8220FFF8) {
  SBX_RACE_HUD_FALLBACK(sub_8220FFF8)
  RaceHudStartCountdown(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210610) {
  SBX_RACE_HUD_FALLBACK(sub_82210610)
  RaceHudStopCountdown(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822107C0) {
  SBX_RACE_HUD_FALLBACK(sub_822107C0)
  RaceHudRunCountdown(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822104A0) {
  SBX_RACE_HUD_FALLBACK(sub_822104A0)
  RaceHudStartIntro(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210600) {
  SBX_RACE_HUD_FALLBACK(sub_82210600)
  RaceHudFinishIntro(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210880) {
  SBX_RACE_HUD_FALLBACK(sub_82210880)
  RaceHudRunIntro(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210450) {
  SBX_RACE_HUD_FALLBACK(sub_82210450)
  RaceHudStartMovie2(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822105F0) {
  SBX_RACE_HUD_FALLBACK(sub_822105F0)
  RaceHudFinishMovie2(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210870) {
  SBX_RACE_HUD_FALLBACK(sub_82210870)
  RaceHudRunMovie2(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210630) {
  SBX_RACE_HUD_FALLBACK(sub_82210630)
  RaceHudDraw(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822107D0) {
  SBX_RACE_HUD_FALLBACK(sub_822107D0)
  RaceHudRunWarning(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210850) {
  SBX_RACE_HUD_FALLBACK(sub_82210850)
  RaceHudDrawWarning(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210890) {
  SBX_RACE_HUD_FALLBACK(sub_82210890)
  RaceHudRunItem(g, HudArg(ctx));
}

// RaceHud::ShowItem: r4 the item, -1 none.
extern "C" GUEST_FUNC(sub_822113A0) {
  SBX_RACE_HUD_FALLBACK(sub_822113A0)
  ShowItem(g, HudArg(ctx), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82211FA0) {
  SBX_RACE_HUD_FALLBACK(sub_82211FA0)
  RaceHudUpdateItem(g, HudArg(ctx));
}

// RaceHud::SetSpeed: r4 the speed.
extern "C" GUEST_FUNC(sub_82211FC8) {
  SBX_RACE_HUD_FALLBACK(sub_82211FC8)
  SetSpeed(HudArg(ctx), ctx.r4.u32);
}

// RaceHud::GaugeFloat: f1 the value, r5 the slot.
extern "C" GUEST_FUNC(sub_82212098) {
  SBX_RACE_HUD_FALLBACK(sub_82212098)
  GaugeFloat(HudArg(ctx)->dashboard_movie, 0, float(ctx.f1.f64), ctx.r5.s32);
}

// RaceHud::GaugeInt119 and GaugeInt149: r4 the value, r5 the slot.
extern "C" GUEST_FUNC(sub_82212218) {
  SBX_RACE_HUD_FALLBACK(sub_82212218)
  GaugeInt(HudArg(ctx)->dashboard_movie, 0, ctx.r4.u32, ctx.r5.s32, 119, 1);
}

extern "C" GUEST_FUNC(sub_82212308) {
  SBX_RACE_HUD_FALLBACK(sub_82212308)
  GaugeInt(HudArg(ctx)->dashboard_movie, 0, ctx.r4.u32, ctx.r5.s32, 149, 2);
}

// RaceHud::UpdateExtraGauges: f1, r5 and r6 the gauges' values.
extern "C" GUEST_FUNC(sub_82212EB8) {
  SBX_RACE_HUD_FALLBACK(sub_82212EB8)
  RaceHud* hud = HudArg(ctx);
  UpdateExtraGauges(hud->dashboard_movie, 0, hud->gauge_slots, float(ctx.f1.f64), ctx.r5.u32,
                    ctx.r6.u32);
}

// RaceHud::SetGear: r4 the gear.
extern "C" GUEST_FUNC(sub_82210B38) {
  SBX_RACE_HUD_FALLBACK(sub_82210B38)
  SetGear(Node(HudArg(ctx)->dashboard_movie, -1, 11), ctx.r4.s32);
}

// RaceHud::SetTach, SetBoost and SetNitrous: f1 the value.
extern "C" GUEST_FUNC(sub_82210AE0) {
  SBX_RACE_HUD_FALLBACK(sub_82210AE0)
  SetTach(HudArg(ctx), float(ctx.f1.f64));
}

extern "C" GUEST_FUNC(sub_82210BA0) {
  SBX_RACE_HUD_FALLBACK(sub_82210BA0)
  SetBoost(HudArg(ctx), float(ctx.f1.f64));
}

extern "C" GUEST_FUNC(sub_82212400) {
  SBX_RACE_HUD_FALLBACK(sub_82212400)
  SetNitrous(HudArg(ctx), float(ctx.f1.f64));
}

// RaceHud::UpdateSign: r4 the highlight.
extern "C" GUEST_FUNC(sub_82210C88) {
  SBX_RACE_HUD_FALLBACK(sub_82210C88)
  UpdateSign(g, HudArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82211278) {
  SBX_RACE_HUD_FALLBACK(sub_82211278)
  UpdatePlaceName(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82212480) {
  SBX_RACE_HUD_FALLBACK(sub_82212480)
  UpdateSigns(g, HudArg(ctx), ctx.r4.u32);
}

// RaceHud::SetTime: r4 the time word's address.
extern "C" GUEST_FUNC(sub_822114B8) {
  SBX_RACE_HUD_FALLBACK(sub_822114B8)
  SetTime(HudArg(ctx), *guest::At<u32_be>(ctx.r4.u32));
}

// The splits' times: r4 the time word's address, r5 the first node.
extern "C" GUEST_FUNC(sub_822115C8) {
  SBX_RACE_HUD_FALLBACK(sub_822115C8)
  SetSplitTime(HudArg(ctx), *guest::At<u32_be>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_822116D0) {
  SBX_RACE_HUD_FALLBACK(sub_822116D0)
  SetSplitLapTime(HudArg(ctx), *guest::At<u32_be>(ctx.r4.u32), ctx.r5.s32);
}

// RaceHud::SetDistance: f1 the distance.
extern "C" GUEST_FUNC(sub_822127B8) {
  SBX_RACE_HUD_FALLBACK(sub_822127B8)
  SetDistance(HudArg(ctx), ctx.f1.f64);
}

// RaceHud::UpdateRacerBar: r4 the bar, r5 the racer.
extern "C" GUEST_FUNC(sub_822124F8) {
  SBX_RACE_HUD_FALLBACK(sub_822124F8)
  UpdateRacerBar(g, HudArg(ctx), ctx.r4.s32, ctx.r5.s32);
}

// RaceHud::ShowSplits: r4 the lap record.
extern "C" GUEST_FUNC(sub_82212910) {
  SBX_RACE_HUD_FALLBACK(sub_82212910)
  ShowSplits(g, HudArg(ctx), guest::At<LapRecord>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82211848) {
  SBX_RACE_HUD_FALLBACK(sub_82211848)
  ShowLinkCounts(HudArg(ctx));
}

// The players' names: r4 the buffer, returned.
extern "C" GUEST_FUNC(sub_822117D8) {
  SBX_RACE_HUD_FALLBACK(sub_822117D8)
  ctx.r3.u64 = PlayerName(g, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82213268) {
  SBX_RACE_HUD_FALLBACK(sub_82213268)
  ctx.r3.u64 = LinkPlayerName(g, ctx.r4.u32);
}

// The panels' set-ups.
extern "C" GUEST_FUNC(sub_82211C88) {
  SBX_RACE_HUD_FALLBACK(sub_82211C88)
  SetUpRacers(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210150) {
  SBX_RACE_HUD_FALLBACK(sub_82210150)
  SetUpTimer(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822129F0) {
  SBX_RACE_HUD_FALLBACK(sub_822129F0)
  SetUpSplits(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82213308) {
  SBX_RACE_HUD_FALLBACK(sub_82213308)
  SetUpTwoBars(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82210340) {
  SBX_RACE_HUD_FALLBACK(sub_82210340)
  SetUpMode4(HudArg(ctx));
}

// RaceHud::SetMode: r4 the mode.
extern "C" GUEST_FUNC(sub_822134F0) {
  SBX_RACE_HUD_FALLBACK(sub_822134F0)
  RaceHudSetMode(g, HudArg(ctx), ctx.r4.u32);
}

// The panels' ticks.
extern "C" GUEST_FUNC(sub_82212F50) {
  SBX_RACE_HUD_FALLBACK(sub_82212F50)
  TickRacers(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82212AE0) {
  SBX_RACE_HUD_FALLBACK(sub_82212AE0)
  TickTimer(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82212BD0) {
  SBX_RACE_HUD_FALLBACK(sub_82212BD0)
  TickSplits(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82212E00) {
  SBX_RACE_HUD_FALLBACK(sub_82212E00)
  TickTwoBars(g, HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_82212E50) {
  SBX_RACE_HUD_FALLBACK(sub_82212E50)
  TickMode4(g, HudArg(ctx));
}

// RaceHud::UpdateRecordingFull: r4 InputRecording::HasRoom's answer.
extern "C" GUEST_FUNC(sub_82210BE8) {
  SBX_RACE_HUD_FALLBACK(sub_82210BE8)
  UpdateRecordingFull(g, HudArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822131D0) {
  SBX_RACE_HUD_FALLBACK(sub_822131D0)
  RaceHudTickPanel(g, HudArg(ctx));
}

// RaceHud::Tick: r4 the signs' highlight.
extern "C" GUEST_FUNC(sub_822130F8) {
  SBX_RACE_HUD_FALLBACK(sub_822130F8)
  RaceHudTick(g, HudArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822108F0) {
  SBX_RACE_HUD_FALLBACK(sub_822108F0)
  RaceHudUpdateView(HudArg(ctx));
}

extern "C" GUEST_FUNC(sub_822109D8) {
  SBX_RACE_HUD_FALLBACK(sub_822109D8)
  RaceHudUpdateWarning(g, HudArg(ctx));
}

// Two empty functions of the HUD's.
extern "C" GUEST_FUNC(sub_82210868) {
  SBX_RACE_HUD_FALLBACK(sub_82210868)
}

extern "C" GUEST_FUNC(sub_82211FC0) {
  SBX_RACE_HUD_FALLBACK(sub_82211FC0)
}

// --- The lap records' times: r3 the result's word, r4 the record.

extern "C" GUEST_FUNC(sub_820FF620) {
  SBX_RACE_HUD_FALLBACK(sub_820FF620)
  const uint32_t out = ctx.r3.u32;
  *guest::At<u32_be>(out) = LapSum(g, guest::At<LapRecord>(ctx.r4.u32));
  ctx.r3.u64 = out;
}

// LapRecord::Clear: r3 the record.
extern "C" GUEST_FUNC(sub_820FF6F0) {
  SBX_RACE_HUD_FALLBACK(sub_820FF6F0)
  LapClear(g, guest::At<LapRecord>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820FF778) {
  SBX_RACE_HUD_FALLBACK(sub_820FF778)
  const uint32_t out = ctx.r3.u32;
  *guest::At<u32_be>(out) = LapTotal(g, guest::At<LapRecord>(ctx.r4.u32));
  ctx.r3.u64 = out;
}

// --- The holder: r3 the holder unless said.

// RaceScreens::MovieMask: r4 the play mode.
extern "C" GUEST_FUNC(sub_8220F970) {
  SBX_RACE_HUD_FALLBACK(sub_8220F970)
  ctx.r3.u64 = MovieMask(ctx.r4.u32);
}

// MovieMask's case 0, which the recompiler made a function.
extern "C" GUEST_FUNC(sub_8220F9A4) {
  SBX_RACE_HUD_FALLBACK(sub_8220F9A4)
  ctx.r3.u64 = MovieMask(0);
}

// RaceScreens::Init: r4 the play mode.
extern "C" GUEST_FUNC(sub_8220FB28) {
  SBX_RACE_HUD_FALLBACK(sub_8220FB28)
  InitScreens(g, guest::At<RaceScreens>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8220F920) {
  SBX_RACE_HUD_FALLBACK(sub_8220F920)
  DestructScreens(g, reinterpret_cast<RaceScreens*>(guest::Host(ctx.r3.u32)));
}

// RaceScreens::Create: r3 the play mode.
extern "C" GUEST_FUNC(sub_8220FCC8) {
  SBX_RACE_HUD_FALLBACK(sub_8220FCC8)
  RaceScreensCreate(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8220FAA0) {
  SBX_RACE_HUD_FALLBACK(sub_8220FAA0)
  RaceScreensDestroy(g);
}

// RaceScreens::DrawPauseMenu and DrawAfterRaceMenu.
extern "C" GUEST_FUNC(sub_8220FA90) {
  SBX_RACE_HUD_FALLBACK(sub_8220FA90)
  game::PauseMenuDraw(g,
                      guest::At<game::PauseMenu>(guest::At<RaceScreens>(ctx.r3.u32)->pause_menu));  // PauseMenu::Draw
}

extern "C" GUEST_FUNC(sub_8220FA98) {
  SBX_RACE_HUD_FALLBACK(sub_8220FA98)
  AfterRaceMenuDraw(g, At<AfterRaceScreen>(guest::At<RaceScreens>(ctx.r3.u32)->after_race_menu));
}

// RaceScreens::StopCountdown
extern "C" GUEST_FUNC(sub_8220FA88) {
  SBX_RACE_HUD_FALLBACK(sub_8220FA88)
  RaceHudStopCountdown(g, &guest::At<RaceScreens>(ctx.r3.u32)->hud);
}

// The race dialog's +36 set (no arguments).
void game::RaceDialogSetConfirmed() { At<DialogFlags>(Global(kRaceDialog))->confirmed = 1; }
extern "C" GUEST_FUNC(sub_8220FA68) {
  SBX_RACE_HUD_FALLBACK(sub_8220FA68)
  game::RaceDialogSetConfirmed();
}

// A jump to sub_8228FAB0 (OnlineMatch::Free, reading no registers).
void game::RaceFreeOnlineMatch(Guest& g) { OnlineMatchFree(g); }
extern "C" GUEST_FUNC(sub_8220FA80) {
  SBX_RACE_HUD_FALLBACK(sub_8220FA80)
  game::RaceFreeOnlineMatch(g);
}

// The system link's results: 1 unless the dialog is up (+32 1), the link
// menu's +340 is 0 (then its +344 = 1) or sub_82218888 says no (then the
// results dialog's +20 = 1).
uint32_t game::SystemLinkResultsReady(Guest& g) {
  uint32_t ready = 1;
  if (At<DialogFlags>(Global(kRaceDialog))->busy == 1) {
    ready = 0;
  }
  SystemLinkFlags* link = At<SystemLinkFlags>(Global(kSystemLinkMenu));
  if (link->ready == 0) {
    ready = 0;
    link->waiting = 1;
  }
  if (AfterRaceMenuNotOnList() == 0) {
    ready = 0;
    At<ResultsDialogFlags>(Global(kResultsDialog))->waiting = 1;
  }
  return ready;
}
extern "C" GUEST_FUNC(sub_8220FC18) {
  SBX_RACE_HUD_FALLBACK(sub_8220FC18)
  ctx.r3.u64 = game::SystemLinkResultsReady(g);
}

void game::SystemLinkResultsDone() {
  At<ResultsDialogFlags>(Global(kResultsDialog))->waiting = 0;
  At<SystemLinkFlags>(Global(kSystemLinkMenu))->done = 1;
}
extern "C" GUEST_FUNC(sub_8220FCA0) {
  SBX_RACE_HUD_FALLBACK(sub_8220FCA0)
  game::SystemLinkResultsDone();
}

// --- The alternate HUD: r3 its slot (the holder's +1004) unless said.

extern "C" GUEST_FUNC(sub_82214918) {
  SBX_RACE_HUD_FALLBACK(sub_82214918)
  AltHudRunMovie(g);
}

namespace {
AltHudSlot* SlotArg(PPCContext& ctx) { return guest::At<AltHudSlot>(ctx.r3.u32); }
}  // namespace

extern "C" GUEST_FUNC(sub_82214A90) {
  SBX_RACE_HUD_FALLBACK(sub_82214A90)
  AltHudShowPanels(SlotArg(ctx));
}

// AltHud::SetUp: r4 the player.
extern "C" GUEST_FUNC(sub_82215968) {
  SBX_RACE_HUD_FALLBACK(sub_82215968)
  AltHudSetUp(g, SlotArg(ctx), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82215490) {
  SBX_RACE_HUD_FALLBACK(sub_82215490)
  AltHudToggleView(g, SlotArg(ctx));
}

extern "C" GUEST_FUNC(sub_822157D0) {
  SBX_RACE_HUD_FALLBACK(sub_822157D0)
  ctx.r3.u64 = AltHudTick(g, SlotArg(ctx)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822148C0) {
  SBX_RACE_HUD_FALLBACK(sub_822148C0)
  AltHudDestroy(g, SlotArg(ctx));
}

extern "C" GUEST_FUNC(sub_82214818) {
  SBX_RACE_HUD_FALLBACK(sub_82214818)
  MakeAltHud(g, SlotArg(ctx));
}

extern "C" GUEST_FUNC(sub_82214958) {
  SBX_RACE_HUD_FALLBACK(sub_82214958)
  AltSetUpGauges(g, SlotArg(ctx));
}

extern "C" GUEST_FUNC(sub_822155A8) {
  SBX_RACE_HUD_FALLBACK(sub_822155A8)
  AltSetUpExtraGauges(SlotArg(ctx));
}

// AltHud::PowerClass: r4 the racer record.
extern "C" GUEST_FUNC(sub_82213568) {
  SBX_RACE_HUD_FALLBACK(sub_82213568)
  ctx.r3.u64 = PowerClass(g, ctx.r4.u32);
}

// AltHud::SetSpeed and SetBigSpeed: r4 the speed.
extern "C" GUEST_FUNC(sub_82214B18) {
  SBX_RACE_HUD_FALLBACK(sub_82214B18)
  AltSetSpeed(ctx.r4.u32, 21);
}

extern "C" GUEST_FUNC(sub_82214C00) {
  SBX_RACE_HUD_FALLBACK(sub_82214C00)
  AltSetSpeed(ctx.r4.u32, 4);
}

// The gauges: f1 or r4 the value, r5 the slot.
extern "C" GUEST_FUNC(sub_82214CE8) {
  SBX_RACE_HUD_FALLBACK(sub_82214CE8)
  GaugeFloat(AltMovie(), kAltGauges, float(ctx.f1.f64), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82214E80) {
  SBX_RACE_HUD_FALLBACK(sub_82214E80)
  GaugeInt(AltMovie(), kAltGauges, ctx.r4.u32, ctx.r5.s32, 119, 1);
}

extern "C" GUEST_FUNC(sub_82214F88) {
  SBX_RACE_HUD_FALLBACK(sub_82214F88)
  GaugeInt(AltMovie(), kAltGauges, ctx.r4.u32, ctx.r5.s32, 149, 2);
}

// AltHud::ShowGauge: r4 the slot, r5 shown.
extern "C" GUEST_FUNC(sub_82215098) {
  SBX_RACE_HUD_FALLBACK(sub_82215098)
  ShowGauge(AltMovie(), kAltGauges, ctx.r4.s32, ctx.r5.u32);
}

// AltHud::UpdateExtraGauges: f1, r5 and r6.
extern "C" GUEST_FUNC(sub_82215738) {
  SBX_RACE_HUD_FALLBACK(sub_82215738)
  UpdateExtraGauges(AltMovie(), kAltGauges, SlotArg(ctx)->hud->gauge_slots, float(ctx.f1.f64),
                    ctx.r5.u32, ctx.r6.u32);
}

// AltHud::SetTach and SetBoost: f1 the value.
extern "C" GUEST_FUNC(sub_82215100) {
  SBX_RACE_HUD_FALLBACK(sub_82215100)
  AltHud* hud = SlotArg(ctx)->hud;
  HudCurveEval(&hud->tach_curve, float(ctx.f1.f64));
  Node(AltMovie(), kAltGauges, 7)->rotation = hud->tach_curve.output + kNeedleOffset;
}

extern "C" GUEST_FUNC(sub_82215250) {
  SBX_RACE_HUD_FALLBACK(sub_82215250)
  AltHud* hud = SlotArg(ctx)->hud;
  HudCurveEval(&hud->boost_curve, float(ctx.f1.f64));
  Node(AltMovie(), kAltGauges, 5)->rotation = hud->boost_curve.output;
}

// AltHud::SetGear: r4 the gear.
extern "C" GUEST_FUNC(sub_82215178) {
  SBX_RACE_HUD_FALLBACK(sub_82215178)
  SetGear(Node(AltMovie(), -1, 23), ctx.r4.s32);
}

// AltHud::SetNode25: r4 shown.
extern "C" GUEST_FUNC(sub_822151F8) {
  SBX_RACE_HUD_FALLBACK(sub_822151F8)
  Node(AltMovie(), -1, 25)->visible = ctx.r4.u32;
}

// AltHud::SetNitrous, SetThrottle, SetBrake, SetSteering: f1 the value.
extern "C" GUEST_FUNC(sub_822152B8) {
  SBX_RACE_HUD_FALLBACK(sub_822152B8)
  AltSetNitrous(SlotArg(ctx), float(ctx.f1.f64));
}

extern "C" GUEST_FUNC(sub_82215350) {
  SBX_RACE_HUD_FALLBACK(sub_82215350)
  Node(AltMovie(), -1, 16)->scale_x = float(ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_822153A8) {
  SBX_RACE_HUD_FALLBACK(sub_822153A8)
  Node(AltMovie(), -1, 17)->scale_x = float(ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_82215400) {
  SBX_RACE_HUD_FALLBACK(sub_82215400)
  AltSetSteering(float(ctx.f1.f64));
}

// MenuList::Release and PressedX: r3 the list.
extern "C" GUEST_FUNC(sub_82209958) {
  SBX_RACE_HUD_FALLBACK(sub_82209958)
  game::ReleaseMenuList(g, guest::At<MenuList>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82209C98) {
  SBX_RACE_HUD_FALLBACK(sub_82209C98)
  ctx.r3.u64 = MenuListPressedX(g, guest::At<MenuList>(ctx.r3.u32)) ? 1 : 0;
}

// --- The split screen's HUD: r3 the HUD (the holder's +656), r4 a player.

namespace {
SplitHud* SplitArg(PPCContext& ctx) { return guest::At<SplitHud>(ctx.r3.u32); }
}  // namespace

extern "C" GUEST_FUNC(sub_82213658) {
  SBX_RACE_HUD_FALLBACK(sub_82213658)
  SplitHudReset(SplitArg(ctx));
}

// r5 the racer record.
extern "C" GUEST_FUNC(sub_822136D0) {
  SBX_RACE_HUD_FALLBACK(sub_822136D0)
  SplitHudSetUpGauges(g, SplitArg(ctx), ctx.r4.s32, guest::At<RacerRecord>(ctx.r5.u32));
}

// r5 the full nitrous.
extern "C" GUEST_FUNC(sub_82213530) {
  SBX_RACE_HUD_FALLBACK(sub_82213530)
  SplitHudResetNitrous(SplitArg(ctx), ctx.r4.s32, ctx.r5.s32);
}

// SplitHud::SetMode: r4 the mode.
extern "C" GUEST_FUNC(sub_822145F8) {
  SBX_RACE_HUD_FALLBACK(sub_822145F8)
  SplitHudSetMode(g, SplitArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82213838) {
  SBX_RACE_HUD_FALLBACK(sub_82213838)
  SplitSetUpBars(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_82213930) {
  SBX_RACE_HUD_FALLBACK(sub_82213930)
  SplitSetUpPlaces(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_82214618) {
  SBX_RACE_HUD_FALLBACK(sub_82214618)
  SplitHudFinish(SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_82213A50) {
  SBX_RACE_HUD_FALLBACK(sub_82213A50)
  Node(SplitMovie(), -1, 1)->visible = 0;
}

extern "C" GUEST_FUNC(sub_82213AA0) {
  SBX_RACE_HUD_FALLBACK(sub_82213AA0)
  Node(SplitMovie(), -1, 0)->visible = 0;
}

extern "C" GUEST_FUNC(sub_822137D8) {
  SBX_RACE_HUD_FALLBACK(sub_822137D8)
  SplitHudStartCountdown(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_82213AF0) {
  SBX_RACE_HUD_FALLBACK(sub_82213AF0)
  SplitHudStopCountdown(g, SplitArg(ctx));
}

// SplitHud::Run and RunCountdown: r4 draw only.
extern "C" GUEST_FUNC(sub_82213B40) {
  SBX_RACE_HUD_FALLBACK(sub_82213B40)
  SplitHudRun(g, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82213B90) {
  SBX_RACE_HUD_FALLBACK(sub_82213B90)
  SplitHudRunCountdown(g, SplitArg(ctx), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82214638) {
  SBX_RACE_HUD_FALLBACK(sub_82214638)
  SplitHudTick(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_822147F8) {
  SBX_RACE_HUD_FALLBACK(sub_822147F8)
  SplitHudTickPanel(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_822146D8) {
  SBX_RACE_HUD_FALLBACK(sub_822146D8)
  SplitTickBars(g, SplitArg(ctx));
}

extern "C" GUEST_FUNC(sub_82214720) {
  SBX_RACE_HUD_FALLBACK(sub_82214720)
  SplitTickTimer(g, SplitArg(ctx));
}

// r5 the speed, the gear, or shown; f1 the tachometer's or nitrous's value.
extern "C" GUEST_FUNC(sub_82213C40) {
  SBX_RACE_HUD_FALLBACK(sub_82213C40)
  SplitSetSpeed(ctx.r4.s32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82213DE0) {
  SBX_RACE_HUD_FALLBACK(sub_82213DE0)
  SetGear(Node(SplitMovie(), kPlayerScenes[ctx.r4.s32], 4), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82213E88) {
  SBX_RACE_HUD_FALLBACK(sub_82213E88)
  Node(SplitMovie(), kPlayerScenes[ctx.r4.s32], 6)->visible = ctx.r5.u32;
}

extern "C" GUEST_FUNC(sub_82213D48) {
  SBX_RACE_HUD_FALLBACK(sub_82213D48)
  SplitSetTach(SplitArg(ctx), ctx.r4.s32, float(ctx.f1.f64));
}

extern "C" GUEST_FUNC(sub_82213F00) {
  SBX_RACE_HUD_FALLBACK(sub_82213F00)
  SplitSetNitrous(SplitArg(ctx), ctx.r4.s32, float(ctx.f1.f64));
}

// SplitHud::UpdateBar: r5 the target.
extern "C" GUEST_FUNC(sub_82213FB8) {
  SBX_RACE_HUD_FALLBACK(sub_82213FB8)
  SplitUpdateBar(g, SplitArg(ctx), ctx.r4.s32, ctx.r5.s32);
}

// SplitHud::SetTime: r5 the time word's address.
extern "C" GUEST_FUNC(sub_82214210) {
  SBX_RACE_HUD_FALLBACK(sub_82214210)
  SplitSetTime(ctx.r4.s32, *guest::At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82214360) {
  SBX_RACE_HUD_FALLBACK(sub_82214360)
  SplitSetDistance(ctx.r4.s32, ctx.f1.f64);
}

// SplitHud::SetPlace: r5 the place.
extern "C" GUEST_FUNC(sub_822144F0) {
  SBX_RACE_HUD_FALLBACK(sub_822144F0)
  SplitSetPlace(g, SplitArg(ctx), ctx.r4.s32, ctx.r5.s32);
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_82213528) {
  SBX_RACE_HUD_FALLBACK(sub_82213528)
  (void)g;
}
extern "C" GUEST_FUNC(sub_82214610) {
  SBX_RACE_HUD_FALLBACK(sub_82214610)
  (void)g;
}
extern "C" GUEST_FUNC(sub_82214630) {
  SBX_RACE_HUD_FALLBACK(sub_82214630)
  (void)g;
}
extern "C" GUEST_FUNC(sub_82214810) {
  SBX_RACE_HUD_FALLBACK(sub_82214810)
  (void)g;
}
