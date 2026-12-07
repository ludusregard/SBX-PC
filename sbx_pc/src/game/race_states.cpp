// The race mode's state machine handlers and ticks (--native_race_states).
// States advance by messages the ticks post on the dispatcher.
// Still recompiled: screen fades, the loading screen, AI driver group calls,
// replay recording, the racer manager and start placing.

#include "game/math.h"
#include "game/race_states.h"

#include "base/settings.h"
#include "game/data_tables.h"
#include "game/menu.h"
#include "game/physics.h"
#include "game/load_poll.h"
#include "game/race_scene.h"
#include "game/race_setup.h"
#include "game/race_world.h"
#include "game/save_data.h"
#include "game/track_route.h"
#include "game/vehicle.h"

#include <cmath>

#include <simde/x86/sse4.1.h>

SBX_SETTING_BOOL(native_race_states, true, "Overrides", "Race", "Race state machine and results.");

namespace game::race_states {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using track_route::Place;
using track_route::Route;
using track_route::Section;

namespace {

// Fade quad alpha (255 black) and layer 0's fade-out/fade-in counts.
constexpr uint32_t kFadeAlpha = 0x82694DB4;
constexpr uint32_t kFadeOutCount = 0x82694DBC;
constexpr uint32_t kFadeInCount = 0x82694DC4;
// Cleared when the standing start begins.
constexpr uint32_t kStandingStartWord = 0x826B65D0;

constexpr uint32_t kFadeInScreen = 0x82001BE4;   // 5
constexpr uint32_t kFadeOutScreen = 0x82001BE8;  // 15

constexpr int32_t kLoadingText = 669;
// Minimum load wait, and when the loading screen starts showing.
constexpr uint32_t kLeastLoadTicks = 30;
constexpr uint32_t kLoadingScreenTicks = 90;
// 4 s.
constexpr uint32_t kCountdownTicks = 120;
constexpr uint32_t kFreeStartTicks = 90;
constexpr uint32_t kCalledOffTicks = 30;
// RacersStill: ticks with no contact.
constexpr uint32_t kStillTicks = 30;
constexpr int32_t kStartSp = 12000;
constexpr uint32_t kSettleTicks = 900;
constexpr uint32_t kSignInState = 0x826AA81C;
constexpr uint32_t kSignInReason = 0x826AA83C;
// 1 minute.
constexpr uint32_t kDemoTicks = 1800;
constexpr uint32_t kDemoStartAction = 152;
constexpr uint32_t kMapperPressedSlot = 10;  // ActionMapper's "pressed" (its vtable +40).
// Offsets in the race mode.
constexpr uint32_t kDispatcherInRaceMode = 36;
constexpr uint32_t kCameraInRaceMode = 10512;
// RacersClose (0x82002534).
constexpr float kCloseDistance = 50.0f;

// RaceData::play_mode values.
constexpr uint32_t kDemo = 0;
constexpr uint32_t kReplayMode = 5;
constexpr uint32_t kTwoPlayers = 6;
constexpr uint32_t kFreeRunLinks = 2;  // RaceData::race_mode.

// Stages::Type.
constexpr uint32_t kFreeRunStage = 4;


RaceData* TheRaceData() { return At<RaceData>(*At<u32_be>(kRaceData)); }
// camera_flags is the race's flags word.
u32_be& Flags() { return TheRaceData()->camera_flags; }
uint32_t StagesAddress() { return AddressOf(&TheRaceData()->stages); }
const Route* TheRoute() { return At<Route>(track_route::kRoute); }
RaceRacers* Manager() { return At<RaceRacers>(*At<u32_be>(kRaceRacers)); }

// The game's scalar float math runs with flush-to-zero off.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

bool FadesDone() { return (*At<u32_be>(kFadeInCount) | *At<u32_be>(kFadeOutCount)) == 0; }
bool ScreenBlack() { return int32_t(*At<u32_be>(kFadeAlpha)) == 255; }

void FadeIn(Guest& g) { g.Call(sub_8209D158, uint32_t(*At<u32_be>(kFadeInScreen)), 0u, 0u, 0u, 0u); }
void FadeOut(Guest& g) { g.Call(sub_8209D1E8, uint32_t(*At<u32_be>(kFadeOutScreen)), 0u, 0u, 0u, 0u); }

// The loading screen (recompiled).
void ShowLoadingScreen(Guest& g) { g.Call(sub_82245470, 0u, 2u, kLoadingText); }
void RunLoadingScreen(Guest& g) { g.Call(sub_82245438, -1); }
void FinishLoadingScreen(Guest& g) { g.Call(sub_82245618, -1); }
bool Loading(Guest& g) { return g.Call(sub_8209D8D0) != 0; }  // Archive::QueueLength

void Post(MessageDispatcher* dispatcher, uint32_t id) {
  dispatcher->queued += 1;
  const uint32_t slot = (dispatcher->read + dispatcher->queued - 1) % MessageDispatcher::kQueue;
  game::Message& message = dispatcher->queue[slot];
  message.id = id;
  message.arguments[0] = 0;
  message.arguments[1] = 0;
}

int32_t RacerCount(Guest& g) { return game::RaceRacerCount(); }

// Stages::HasRacer
bool InStage(Guest& g, int32_t record) {
  return g.Call(sub_820FFE48, StagesAddress(), record, -1) != 0;
}

// RaceStates::CarsLoaded
bool CarsLoaded(Guest& g) {
  for (int32_t i = 0; i < RacerCount(g); i++) {
    const game::RaceRacer* racer = game::TheRaceManager()->racers[i];
    if (!InStage(g, racer->record)) {
      continue;
    }
    const game::RaceSceneCar* car = guest::Element<game::RaceSceneCar>(
        AddressOf(game::TheRaceScene()->cars.cars), racer->vehicle);
    if (car->pool_slot == -1 || car->model == nullptr ||
        game::SceneModelPollLoad(g, car->model) == 0) {
      return false;
    }
  }
  return true;
}

// By guest address, as the original's arithmetic.
const RacerRecord* RecordAt(int32_t record) {
  return guest::Element<RacerRecord>(AddressOf(TheRaceData()->racers.records), uint32_t(record));
}

bool IsPlayerRecord(int32_t record) {
  return (RecordAt(record)->car.unknown_3888 & RacerFlags::kPlayer) != 0;
}

// The manager's entry for the first player record, or null.
RaceRacer* PlayerRacer(Guest& g) {
  const Racers& racers = TheRaceData()->racers;
  const int32_t count = int32_t(racers.unknown_444768[0]);
  for (int32_t record = 0; record < count; record++) {
    if (IsPlayerRecord(record)) {
      return At<RaceRacer>(g.Call(sub_8216E450, record));  // RaceManager::EntryOfRecord
    }
  }
  return nullptr;
}

// RaceManager::EntryOfRecord's result (0 when the manager lacks the record).
RaceRacer* RacerAt(uint32_t address) { return reinterpret_cast<RaceRacer*>(guest::Host(address)); }

// RaceEntries::At's result. With no entry it's 0 and the game reads the
// zero page; so does this.
const RaceEntry* EntryAt(uint32_t address) {
  return reinterpret_cast<const RaceEntry*>(guest::Host(address));
}

const Section* SectionOf(uint16_t number) { return TheRoute()->SectionAt(number); }

// Squared length as vmsum3fp computes it.
float SquaredLength(Guest& g, float x, float y, float z) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 v = simde_mm_set_ps(x, y, z, 1.0f);
  const float squared = simde_mm_cvtss_f32(simde_mm_dp_ps(v, v, 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return squared;
}

// A loading wait's tick: calls `done` once nothing is queued and
// kLeastLoadTicks have passed.
template <typename Done>
void LoadingWait(Guest& g, RaceStates* states, Done done) {
  if (!Loading(g) && states->ticks > kLeastLoadTicks) {
    done();
    return;
  }
  states->ticks = states->ticks + 1;
  if (states->ticks >= kLoadingScreenTicks) {
    RunLoadingScreen(g);
  }
}

void FinishLoad(Guest& g, MessageDispatcher* dispatcher) {
  FadeIn(g);
  Post(dispatcher, RaceMessage::kLoaded);
  Flags() &= ~RaceFlags::kStarted;
  Post(dispatcher, RaceMessage::kLoadingDone);
}

}  // namespace

// --- Checks on the racers before a start ---

// RaceStates::RacersNear: every non-player racer on the player's section or
// one linked from its own.
bool RacersNear(Guest& g) {
  int32_t player_section = 0;
  if (RaceRacer* player = PlayerRacer(g)) {
    player_section = int16_t(VehicleGet(player->vehicle)->route_position.section);
  }
  for (int32_t i = 0; i < RacerCount(g); i++) {
    const RaceRacer* racer = Manager()->racers[i];
    if (!InStage(g, racer->record) || IsPlayerRecord(racer->record)) {
      continue;
    }
    const Vehicle* vehicle = VehicleGet(racer->vehicle);
    const Section* section = SectionOf(vehicle->route_position.section);
    if (player_section == int16_t(vehicle->route_position.section)) {
      continue;
    }
    bool linked = false;
    for (int link = 0; link < 10; link++) {
      const int32_t to = section->links[link].section;
      if (to != -1 && player_section == to) {
        linked = true;
        break;
      }
    }
    if (!linked) {
      return false;
    }
  }
  return true;
}

// RaceStates::RacersClose: by slice centers. Without a player record the
// original reads stale stack data, so it runs then.
bool RacersClose(Guest& g) {
  const RaceRacer* player = PlayerRacer(g);
  if (player == nullptr) {
    return g.Call(__imp__sub_82163B20) != 0;
  }
  ScalarFloats(g);
  const track_route::Point3 center =
      SectionOf(player->place.section)->SliceAt(player->place.slice).center;
  for (int32_t i = 0; i < RacerCount(g); i++) {
    const RaceRacer* racer = Manager()->racers[i];
    if (!InStage(g, racer->record) || IsPlayerRecord(racer->record)) {
      continue;
    }
    ScalarFloats(g);
    const track_route::Point3& other =
        SectionOf(racer->place.section)->SliceAt(racer->place.slice).center;
    const float dx = center.x - other.x;
    const float dy = center.y - other.y;
    const float dz = center.z - other.z;
    const float distance = std::sqrt(SquaredLength(g, dx, dy, dz));
    if (distance > kCloseDistance) {
      return false;
    }
  }
  return true;
}

// RaceStates::RacersStill
bool RacersStill(Guest& g, u32_be* still_ticks) {
  const int32_t count = RacerCount(g);
  bool touching = false;
  for (int32_t i = 0; i < count; i++) {
    const Vehicle* vehicle = VehicleGet(Manager()->racers[i]->vehicle);
    if (vehicle->dynamics.collision_object->contacts != 0 || (vehicle->contact_flags & 0x7) != 0) {
      touching = true;
      break;
    }
  }
  if (touching) {
    *still_ticks = 0;
  } else if (int32_t(*still_ticks) < int32_t(kStillTicks)) {
    *still_ticks = *still_ticks + 1;
  }
  return int32_t(*still_ticks) >= int32_t(kStillTicks);
}

// --- Stages ---

// RaceStates::NewStage: called from the free run's link tick. A rival with
// an item starts the item's event, or its screen when locked (then false).
bool NewStage(Guest& g, int32_t player, int32_t rival) {
  const uint32_t stages = StagesAddress();
  g.Call(sub_82101A50, stages);  // Stages::Clear
  const RacerRecord* record = RecordAt(Manager()->racers[rival]->record);
  if (record->unknown_3912 != -1) {
    if (g.Call(sub_82141F50, int32_t(record->unknown_3912)) != 0) {
      race_setup::SetUpRival(g, 48, int32_t(record->unknown_3912), false);
      return true;
    }
    const uint32_t save = g.Call(sub_82105790, 0u);  // SaveData::Of
    g.Call(sub_82111650, save, int32_t(record->unknown_3912));
    return false;
  }
  g.Call(sub_820FFC08, StagesAddress(), int32_t(Manager()->racers[player]->record), 2u, -1);  // Stages::AddRacer
  g.Call(sub_820FFC08, StagesAddress(), int32_t(Manager()->racers[rival]->record), 2u, -1);
  g.Call(sub_820FFBA0, StagesAddress(), 0u, -1);  // Stages::SetType
  return true;
}

namespace {

// Scaled by the record's +3924 level.
int32_t StartingSp(const RacerRecord* record) {
  const int32_t level = int32_t(record->unknown_3924);
  int32_t percent = 100;
  if (level >= 15) {
    percent = 200;
  } else if (level >= 12) {
    percent = 180;
  } else if (level >= 9) {
    percent = 160;
  } else if (level >= 6) {
    percent = 140;
  } else if (level >= 3) {
    percent = 120;
  }
  return int32_t(uint32_t(percent) * uint32_t(kStartSp)) / 100;
}

}  // namespace

// RaceStates::SetUpStage: a record with 0x800 is held; a restarting racer
// goes 2 slices further behind the player each. In a career run the player's
// SP carries over from the previous stage.
void SetUpStage(Guest& g, RaceStates* states) {
  RaceData* race = TheRaceData();
  const uint32_t stages = StagesAddress();
  const RaceRacer* player = PlayerRacer(g);
  if (player == nullptr) {
    // The original places a restarting racer from address 8 here.
    g.Call(__imp__sub_821633C8, states);
    return;
  }
  int32_t stage = 0;
  int32_t carried_sp = kStartSp;
  if (race->play_mode == game::RaceData::kPlayCareer && (race->camera_flags & RaceFlags::kReplay) == 0) {
    stage = int32_t(At<Stages>(stages)->unknown_804);
    if (stage >= 1) {
      const RaceEntry* last = EntryAt(g.Call(sub_820FFFA8, &race->entries, -1));  // RaceEntries::At
      for (int32_t k = 0; k < int32_t(last->unknown_0); k++) {
        if (RecordAt(int32_t(last->parts[k].unknown_0))->car.unknown_3888 & RacerFlags::kPlayer) {
          carried_sp = int32_t(last->parts[k].unknown_784);
          break;
        }
      }
    }
  }
  bool no_items = false;
  ResetProgress(g, states->progress);
  const uint32_t word = g.Call(sub_820FFD58, stages, -1);  // Stages::Word4
  const uint32_t type = g.Call(sub_820FFD38, stages, -1);  // Stages::Type
  SetChecks(states->progress, int32_t(TheRaceData()->play_mode), type, word);
  {
    guest::StackFrame frame(g.ctx, 288);
    const uint32_t route = g.Call(sub_820FFE98, frame.Local(112), StagesAddress(), -1);  // Stages::Words24
    states->progress->Route() = *At<CourseRoute>(route);
  }
  for (i32_be& listed : states->progress->records) {
    listed = -1;
  }
  int32_t step_back = -2;
  uint32_t items_listed = 0;
  for (int32_t k = 0; k < int32_t(g.Call(sub_820FFDC0, stages, -1)); k++) {  // Stages::Word76
    const int32_t index = int32_t(g.Call(sub_820FFDE8, stages, k, -1));       // Stages::Racer
    RacerRecord* record = const_cast<RacerRecord*>(RecordAt(index));
    RaceRacer* racer = RacerAt(g.Call(sub_8216E450, index));  // RaceManager::EntryOfRecord
    racer->flags |= RacerFlags::kInStage;
    if (record->car.unknown_3888 & 0x800) {
      racer->flags |= RacerFlags::kHeld;
    }
    if (racer->flags & RacerFlags::kRestart) {
      racer->flags &= ~RacerFlags::kRestart;
      racer->place.section = player->place.section;
      racer->place.slice = player->place.slice;
      g.Call(sub_8216EDC0, &racer->place, int32_t(int16_t(step_back)), -1);  // RoutePosition::StepToMainRoad
      record->start.section = int16_t(racer->place.section);
      record->start.slice = racer->place.slice;
      step_back -= 2;
    }
    RaceProgress* progress = states->progress;
    progress->entries[int32_t(progress->entry.unknown_0)].racer = racer;
    g.Call(sub_820FFF28, &progress->entry, int32_t(racer->record),
           int32_t(RecordAt(racer->record)->unknown_3912));  // RaceEntry::AddPart
    const int32_t count = int32_t(g.Call(sub_820FFDC0, stages, -1));
    states->progress->entry.parts[k].place = count - k - 1;
    states->progress->entries[k].unknown_528 = int32_t(g.Call(sub_820FFE18, stages, k, -1));  // Stages::RacerWord
    RaceEntryPart& result = states->progress->entry.parts[k];
    result.unknown_784 = uint32_t(StartingSp(record));
    result.unknown_788 = result.unknown_784;
    const uint32_t mode = TheRaceData()->play_mode;
    if (mode == kTwoPlayers && states->progress->StageType() != 1) {
      *reinterpret_cast<u32_be*>(states->progress->entry.unknown_3928) = result.unknown_784;
    } else if (racer->flags & RacerFlags::kFirstHuman) {
      if (mode == kReplayMode || (TheRaceData()->camera_flags & RaceFlags::kReplay) != 0) {
        const RaceEntry* last = EntryAt(g.Call(sub_820FFFA8, &TheRaceData()->entries, -1));
        result.unknown_784 = *reinterpret_cast<const u32_be*>(last->unknown_3928);
      } else if (stage >= 1) {
        const int32_t start = int32_t(result.unknown_784);
        result.unknown_784 = uint32_t(int32_t(uint32_t(stage + 3) * uint32_t(start) * 5u) / 100 + carried_sp);
        if (start < int32_t(result.unknown_784)) {
          result.unknown_784 = uint32_t(start);
        }
      }
      *reinterpret_cast<u32_be*>(states->progress->entry.unknown_3928) = result.unknown_784;
    }
    if ((racer->flags & RacerFlags::kFirstHuman) == 0 && record->unknown_3912 != -1) {
      if (racer->flags & RacerFlags::kHeld2) {
        no_items = true;
      } else if (At<ItemRecord>(g.Call(sub_821172E0, int32_t(record->unknown_3912)))->kind != 0) {  // DataTables::Item
        *guest::Element<i32_be>(AddressOf(states->progress->records), items_listed) = index;
        items_listed++;
        racer->flags |= RacerFlags::kItem;
      }
    }
  }
  if (no_items) {
    for (i32_be& listed : states->progress->records) {
      listed = -1;
    }
  }
  g.Call(sub_8216F838, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::Refresh
  if (g.Call(sub_820FFD80, StagesAddress(), -1) != 0) {      // Stages::IsType2Or3
    Flags() |= RaceFlags::kFlag1000;
  }
  Flags() &= ~RaceFlags::kPaused;
  states->unknown_9620 = 0;
  states->still_ticks = 0;
  states->unknown_9632 = 0;
  states->phase = 0;
  states->ticks = 0;
  ShowLoadingScreen(g);
}

// RaceStates::NextMessage: after the post-stage menu: next stage, end or
// free run. Two players go on until one wins half the stages. A career run
// ends when the last race was won with a run-ending item (kinds 3 to 5).
uint32_t NextMessage(Guest& g, RaceStates* states) {
  RaceData* race = TheRaceData();
  const uint32_t stages = StagesAddress();
  const RaceEntry* last = EntryAt(g.Call(sub_820FFFA8, &race->entries, -1));  // RaceEntries::At
  guest::StackFrame frame(g.ctx, 3184);
  const auto decide = [&]() -> uint32_t {
    if (g.Call(sub_820FFB80, stages) != 0) {  // Stages::HasNext
      if (TheRaceData()->play_mode == kTwoPlayers) {
        const int32_t half = int32_t(uint32_t(At<Stages>(stages)->unknown_800 - 3) >> 1);
        int32_t first = 0;
        int32_t second = 0;
        for (int32_t k = 0; k < int32_t(TheRaceData()->entries.unknown_381792); k++) {
          const RaceEntry* entry = EntryAt(g.Call(sub_820FFFA8, &race->entries, k));
          if (entry->unknown_3920 == 0) {
            break;
          }
          if (entry->unknown_3924 == 1) {
            first++;
          } else if (entry->unknown_3924 == 2) {
            second++;
          }
        }
        return first >= half || second >= half ? RaceMessage::kEnd : RaceMessage::kNextStage;
      }
      if (last->unknown_3924 == 1) {
        return RaceMessage::kNextStage;
      }
    }
    if (g.Call(sub_820FFDB8, StagesAddress()) != 0) {  // Stages::Word808
      return RaceMessage::kEnd;
    }
    if (TheRaceData()->play_mode != game::RaceData::kPlayCareer) {
      return RaceMessage::kFreeRun;
    }
    const uint32_t entry = g.Call(sub_8216E4B0, uint32_t(*At<u32_be>(kRaceRacers)), 1u);  // Race::FindPlayerEntry
    int32_t rival = -1;
    if (g.Call(sub_82141E70) != 0) {  // RaceEvent::Current
      const uint32_t order = frame.Local(80);
      *At<u32_be>(order) = 1;
      rival = int32_t(g.Call(sub_82142C60, entry + 8, order));
    }
    if (rival != -1) {
      race_setup::SetUpRival(g, int32_t(TheRaceData()->rival_course), rival, false);
      return RaceMessage::kNextStage;
    }
    if (last->unknown_3924 != 1) {
      return RaceMessage::kFreeRun;
    }
    for (int32_t k = 0; k < int32_t(last->unknown_0); k++) {
      const RacerRecord* record = RecordAt(int32_t(last->parts[k].unknown_0));
      if (record->unknown_3912 == -1) {
        continue;
      }
      const SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
      const int32_t item = record->unknown_3912;
      if (guest::Element<ItemResult>(AddressOf(save->item_results), uint32_t(item))->wins != 1) {
        continue;
      }
      const uint32_t copy = frame.Local(112);
      g.Call(sub_8258CB90, copy, g.Call(sub_821172E0, item), uint32_t(sizeof(ItemRecord)));  // memcpy
      const int8_t kind = At<ItemRecord>(copy)->kind;
      if (kind == 4 || kind == 5 || kind == 3) {
        return RaceMessage::kEnd;
      }
    }
    return RaceMessage::kFreeRun;
  };
  const uint32_t message = decide();
  ReleaseRacers(g, states->progress);
  ResetProgress(g, states->progress);
  return message;
}

// --- The free run's links ---

namespace {

// RaceStates::LinkTick limits.
constexpr double kSlowSpeed = 5.0;           // 0x820021B4: km/h.
constexpr float kLinkDistance = 15.0f;       // 0x820029A8: m.
constexpr double kLinkAngle = 0.3490658700466156;  // 0x82009790 (a double): 20 degrees, as a float rounds it.
constexpr float kMostSpeedGap = 30.0f;       // 0x82000D54: km/h, either way (0x82008D8C).
constexpr double kLeastLinkSpeed = 45.0;     // 0x8200251C
constexpr double kMostLinkSpeed = 95.0;      // 0x820081FC
// Flashing the lights asks for a battle.
constexpr uint32_t kChallengeInput = 0x100;
constexpr uint32_t kSpecialPlaceBase = 14;   // The save's +6112: the special place's number + 14.

void QuaternionXAxis(Guest& g, uint32_t out, const Vector* q) { g.Call(sub_82291830, out, q); }
float Normalize(Guest& g, uint32_t out, uint32_t in) {
  g.ctx.fpscr.disableFlushMode();
  return game::vec::Normalize(*At<Vector>(out), *At<Vector>(in));
}
void Subtract(Guest& g, uint32_t out, uint32_t a, uint32_t b) {
  g.ctx.fpscr.disableFlushMode();
  game::vec::Sub(*At<Vector>(out), *At<Vector>(a), *At<Vector>(b));
}
float Dot(Guest& g, uint32_t a, uint32_t b) {
  g.ctx.fpscr.disableFlushMode();
  return game::vec::Dot(*At<Vector>(a), *At<Vector>(b));
}

// Vehicle::GetSpeedKmh (recompiled)
double SpeedKmh(Guest& g, Vehicle* vehicle) {
  g.Call(sub_820BFF60, vehicle);
  return g.ctx.f1.f64;
}

Place CarPlace(const Vehicle* vehicle) {
  return Place{int16_t(vehicle->route_position.section), int16_t(vehicle->route_position.slice)};
}

constexpr float kZero = 0.0f;  // 0x82000A24

}  // namespace

// Index of the first racer with the player's car (in_world 0x1), or -1.
int32_t FindPlayerCar(int32_t count) {
  for (int32_t i = 0; i < count; i++) {
    if (VehicleGet(Manager()->racers[i]->vehicle)->in_world & 0x1) {
      return i;
    }
  }
  return -1;
}

// RaceStates::LinkTick: the free run (race mode 2). A special place starts
// its event; flashing the lights at a rival just ahead starts a battle.
void LinkTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  const int32_t count = RacerCount(g);
  const int32_t player = FindPlayerCar(count);
  if (player < 0) {
    // The original reads stale stack data here, so it runs.
    g.Call(__imp__sub_82164500, states, dispatcher);
    return;
  }
  states->progress->item = 0xFFFFFFFFu;
  RaceData* race = TheRaceData();
  race->free_run_ticks = race->free_run_ticks + 1;
  ScalarFloats(g);
  if (!(SpeedKmh(g, VehicleGet(0)) >= kSlowSpeed)) {
    race->free_run_slow_ticks = race->free_run_slow_ticks + 1;
  }
  guest::StackFrame frame(g.ctx, 464);
  const uint32_t place_word = frame.Local(80);
  const auto look_for_stage = [&] {
    const int32_t next = int32_t(g.Call(sub_82141E28, place_word));  // RaceEvent::NextStageAt
    if (next < 0) {
      return;
    }
    g.Call(sub_82101A50, StagesAddress());  // Stages::Clear
    race_setup::SetUpRival(g, 48, next, false);
    Post(dispatcher, RaceMessage::kStageLoad);
  };
  const uint32_t player_handle = Manager()->racers[player]->vehicle;
  Vehicle* car = VehicleGet(player_handle);
  *At<u32_be>(place_word) = track_route::Pack(CarPlace(car));
  const int32_t special = track_route::SpecialSection(TheRoute(), At<Place>(place_word));
  if (special != -1) {
    At<SaveData>(g.Call(sub_82105790, 0u))->unknown_6112 = uint32_t(special) + kSpecialPlaceBase;  // SaveData::Of
    Post(dispatcher, RaceMessage::kFreeRunEvent);
    Flags() &= ~RaceFlags::kFlag8;
    Flags() |= RaceFlags::kFlag10;
    return;
  }
  const CarInput input = *At<CarInput>(*guest::Element<u32_be>(kCarInputs, player_handle & 0xFF));
  const Place place = CarPlace(car);
  ScalarFloats(g);
  const double speed = SpeedKmh(g, car);
  // Ground-plane heading and position, on the stack for the vector library.
  const uint32_t heading = frame.Local(96);
  const uint32_t at = frame.Local(144);
  QuaternionXAxis(g, heading, &car->dynamics.body->rotation);
  At<f32_be>(heading)[1] = kZero;
  Normalize(g, heading, heading);
  *At<Vector>(at) = car->dynamics.body->position;
  At<f32_be>(at)[1] = kZero;
  const uint32_t other_at = frame.Local(128);
  const uint32_t toward = frame.Local(112);
  for (int32_t k = 0; k < count; k++) {
    const uint32_t handle = Manager()->racers[k]->vehicle;
    if (handle == player_handle) {
      continue;
    }
    Vehicle* other = VehicleGet(handle);
    if (other->in_world & 0x4) {
      continue;
    }
    const int16_t other_section = int16_t(other->route_position.section);
    *At<Vector>(other_at) = other->dynamics.body->position;
    At<f32_be>(other_at)[1] = kZero;
    if (other_section != place.section) {
      bool linked = false;
      for (uint16_t link = 0; link < 12; link++) {
        if (other_section == track_route::Link(TheRoute(), uint16_t(place.section), link)) {
          linked = true;
          break;
        }
      }
      if (!linked) {
        continue;
      }
    }
    Subtract(g, toward, other_at, at);
    if (!(Normalize(g, toward, toward) < kLinkDistance)) {
      continue;
    }
    const float facing = Dot(g, toward, heading);
    g.ctx.f1.f64 = kLinkAngle;
    g.Call(sub_8258E218);  // cos
    ScalarFloats(g);
    if (!(facing > float(g.ctx.f1.f64))) {
      continue;
    }
    const float gap = float(speed - SpeedKmh(g, other));
    states->progress->item = uint32_t(RecordAt(Manager()->racers[k]->record)->unknown_3912);
    if ((input.flags & kChallengeInput) == 0 || car->track_state.wrong_way != 0 ||
        !(gap < kMostSpeedGap) || !(gap > -kMostSpeedGap) || !(speed >= kLeastLinkSpeed) ||
        !(speed <= kMostLinkSpeed)) {
      break;
    }
    Post(dispatcher, NewStage(g, player, k) ? RaceMessage::kStageLoad : RaceMessage::kCalledOff);
    return;
  }
  look_for_stage();
}

// --- Handlers ---

void ClearStep(RaceStates* states) { states->step = 0; }
void OnQuit(RaceStates* states) { states->phase = 0; }
void OnQuit2(RaceStates* states) { states->step = 1; }

void FadeInFree(Guest& g, RaceStates* states) {
  states->ticks = 0;
  states->unknown_9620 = 0;
  states->phase = 0;
  FadeIn(g);
}

// RaceStates::Unload
void Unload(Guest& g) {
  g.Call(sub_8258C868, uint32_t(*At<u32_be>(kRaceProgress)));  // operator delete
}

void OnStandingStart(Guest& g, RaceStates* states) {
  states->unknown_9620 = 0;
  states->still_ticks = 0;
  states->unknown_9632 = 0;
  states->phase = 0;
  states->ticks = 0;
  states->settled = 0;
  states->settle_ticks = 0;
  *At<u32_be>(kStandingStartWord) = 0;
  g.Call(sub_82139350);
}

// RaceStates::Begin
void Begin(Guest& g, RaceStates* states) {
  states->ticks = 0;
  states->unknown_9620 = 0;
  states->phase = 0;
  ResetProgress(g, states->progress);
  states->still_ticks = 0;
  states->unknown_9632 = 0;
  states->settled = 0;
  states->settle_ticks = 0;
}

void OnRollingStart(Guest& g, RaceStates* states) {
  if (*At<u32_be>(kFadeAlpha) == 0) {
    FadeOut(g);
  }
  states->phase = 0;
}

void ShowLoading(Guest& g, RaceStates* states) {
  states->ticks = 0;
  ShowLoadingScreen(g);
}

void ShowLoadingFromStart(Guest& g, RaceStates* states) {
  states->phase = 0;
  states->ticks = 0;
  ShowLoadingScreen(g);
}

void QuitFree(Guest& g, RaceStates* states) {
  states->phase = 0;
  states->ticks = 0;
  FadeOut(g);
}

void StartDemo(Guest& g, RaceStates* states) {
  FadeIn(g);
  states->ticks = 0;
}

void OnCountdown(Guest& g, RaceStates* states) {
  if ((Flags() & RaceFlags::kReplay) == 0) {
    g.Call(sub_82104EB0);
    Flags() |= RaceFlags::kHudShown;
  }
  const int32_t type = states->progress->StageType();
  if (type == 3 || type == 2) {
    StartRoute(g, states);
  }
  states->ticks = 0;
}

void OnGo(Guest& g, RaceStates* states) {
  const int32_t type = states->progress->StageType();
  if (type != 3 && type != 2) {
    StartRoute(g, states);
  }
  for (int32_t racer = 0; racer < int32_t(states->progress->entry.unknown_0); racer++) {
    FollowRoute(g, states->progress, racer);
  }
}

void OnStageEnd(Guest& g, RaceStates* states) {
  states->phase = 0;
  Flags() |= RaceFlags::kStageOver;
  FadeOut(g);
}

void ClearRaceFlags() {
  Flags() &= ~RaceFlags::kInputReplayed;
  Flags() &= ~RaceFlags::kHudShown;
  Flags() &= ~RaceFlags::kFlag1000;
  Flags() &= ~RaceFlags::kFlag2000;
}

void OnReplay(Guest& g, RaceStates* states) {
  FadeOut(g);
  states->phase = 0;
  states->still_ticks = 0;
  states->unknown_9632 = 0;
  Flags() |= RaceFlags::kFlag2000;
}

void OnReplayStart(Guest& g, RaceStates* states) {
  states->phase = 0;
  states->ticks = 0;
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t stage = frame.Local(80);
  g.Call(sub_820FFED8, stage, StagesAddress(), -1);  // Stages::Copy
  const bool battle = g.Call(sub_820FFD80, StagesAddress(), -1) != 0;  // Stages::IsType2Or3
  if (battle || (TheRaceData()->play_mode == kTwoPlayers && At<Stage>(stage)->unknown_0 != 1)) {
    Flags() |= RaceFlags::kFlag2000;
  }
  ShowLoadingScreen(g);
}

void OnContinue(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  Post(dispatcher, NextMessage(g, states));
}

void OnWorldLoaded(Guest& g, MessageDispatcher* dispatcher) {
  ShowLoadingScreen(g);
  const uint32_t mode = TheRaceData()->play_mode;
  uint32_t message;
  if (mode == kDemo) {
    message = RaceMessage::kDemoStart;
  } else if (mode == kReplayMode) {
    message = RaceMessage::kReplayAgain;
  } else {
    message = g.Call(sub_820FFD38, StagesAddress(), -1) == kFreeRunStage ? RaceMessage::kFreeStart : RaceMessage::kStageLoad;
  }
  Post(dispatcher, message);
}

// --- Ticks (message 0) ---

void AbortTick(RaceStates* states, MessageDispatcher* dispatcher) {
  if (!ScreenBlack()) {
    return;
  }
  Post(dispatcher, RaceMessage::kAbort);
  states->machine.state = 3;
}

void EndWhenFaded(MessageDispatcher* dispatcher) {
  if (FadesDone()) {
    Post(dispatcher, RaceMessage::kLeaveRace);
  }
}

void AfterRaceTick(RaceStates* states, MessageDispatcher* dispatcher) {
  if (Flags() & RaceFlags::kReplay) {
    Post(dispatcher, TheRaceData()->play_mode == kReplayMode ? RaceMessage::kReplayAgain : RaceMessage::kAfterReplay);
  } else {
    Post(dispatcher, RaceMessage::kAfterRaceMenu);
  }
  states->ticks = 0;
}

// Quit from pause: a race ends with the player retired (reason 1 after OnQuit2).
void QuitTick(RaceStates* states, MessageDispatcher* dispatcher) {
  Post(dispatcher, RaceMessage::kLeftPause);
  Flags() &= ~RaceFlags::kPaused;
  uint32_t message;
  if (TheRaceData()->play_mode == kReplayMode) {
    message = RaceMessage::kEnd;
  } else if (Flags() & RaceFlags::kReplay) {
    message = RaceMessage::kAfterReplay;
  } else {
    states->progress->entry.unknown_3920 = 3;
    states->progress->entry.unknown_3924 = states->step != 0 ? 1 : 2;
    message = RaceMessage::kRaceOver;
  }
  Post(dispatcher, message);
}

void CalledOffTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->ticks < kCalledOffTicks) {
    states->ticks = states->ticks + 1;
    return;
  }
  const bool last = g.Call(sub_820FFDB8, StagesAddress()) != 0;  // Stages::Word808
  Post(dispatcher, last ? RaceMessage::kEnd : RaceMessage::kFreeRun);
  ReleaseRacers(g, states->progress);
  ResetProgress(g, states->progress);
  states->ticks = 0;
}

// Called off when a racer leaves the player's area.
void CountdownTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!RacersNear(g)) {
    Post(dispatcher, RaceMessage::kCalledOff);
    states->ticks = 0;
    states->unknown_9620 = 0;
    g.Call(sub_82138BF0);  // AiDrivers::ClearAll
  } else if (states->ticks >= kCountdownTicks) {
    Post(dispatcher, RaceMessage::kCountdownDone);
    states->ticks = 0;
    states->unknown_9620 = 0;
    Flags() &= ~RaceFlags::kFlag1000;
    Flags() &= ~RaceFlags::kFlag2000;
    g.Call(sub_82138180);  // AiDrivers::ResetAll
  } else {
    states->ticks = states->ticks + 1;
  }
}

// A check that ends the race stops the racer loop.
void RaceTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  RaceCheck check;
  states->progress->entry.clock_ticks = states->progress->entry.clock_ticks + 1;
  const auto ends = [&](RaceCheck answer) {
    check = answer;
    return check.ended != 0;
  };
  bool ended = false;
  for (int32_t racer = 0; racer < int32_t(states->progress->entry.unknown_0); racer++) {
    if (ends(FollowRoute(g, states->progress, racer))) {
      ended = true;
      break;
    }
    const uint32_t checks = states->progress->racer_checks;
    if (checks & ProgressChecks::kTime) {
      CountTime(g, states->progress, racer);
    }
    if (states->progress->racer_checks & ProgressChecks::kLaps) {
      CheckLap(g, states->progress, racer);
    }
    if (states->progress->racer_checks & ProgressChecks::kHits) {
      CountHits(g, states->progress, racer);
    }
    if ((states->progress->racer_checks & ProgressChecks::kFinish) &&
        ends(CheckFinish(g, states->progress, racer))) {
      ended = true;
      break;
    }
    if ((states->progress->racer_checks & ProgressChecks::kDamage) &&
        ends(Damage(g, states->progress, racer))) {
      ended = true;
      break;
    }
  }
  if (!ended) {
    if ((states->progress->stage_checks & ProgressChecks::kDrainSp) &&
        ends(DrainSp(g, states->progress))) {
      ended = true;
    } else if ((states->progress->stage_checks & ProgressChecks::kItem) &&
               ends(CheckItem(g, states->progress))) {
      ended = true;
    } else if (states->progress->stage_checks & ProgressChecks::kRank) {
      Rank(g, states->progress);
    }
  }
  states->progress->entry.unknown_3920 = check.ended;
  states->progress->entry.unknown_3924 = check.reason;
  if (check.ended != 0) {
    Post(dispatcher, states->progress->entry.unknown_3920 == 9 ? RaceMessage::kStageEnd : RaceMessage::kRaceOver);
    g.Call(sub_82138BF0);  // AiDrivers::ClearAll
  }
}

void StandingLoadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->phase == 0) {
    LoadingWait(g, states, [&] {
      FinishLoad(g, dispatcher);
      states->phase = 1;
      FinishLoadingScreen(g);
    });
  } else if (states->phase == 1 && FadesDone()) {
    Post(dispatcher, RaceMessage::kStandingStart);
    states->phase = 0;
  }
}

void MenuLoadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->phase == 0) {
    LoadingWait(g, states, [&] {
      FinishLoad(g, dispatcher);
      states->phase = 1;
      FinishLoadingScreen(g);
    });
  } else if (states->phase == 1 && FadesDone()) {
    Post(dispatcher, RaceMessage::kAfterRaceMenu);
  }
}

// State 15.
void StageReloadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->phase == 0) {
    if (!Loading(g) && states->ticks > kLeastLoadTicks) {
      Post(dispatcher, RaceMessage::kStageLoad);
      FinishLoadingScreen(g);
      return;
    }
    states->ticks = states->ticks + 1;
    if (states->ticks >= kLoadingScreenTicks) {
      RunLoadingScreen(g);
    }
  } else if (states->phase == 1 && FadesDone()) {
    Post(dispatcher, RaceMessage::kStageLoad);
  }
}

void ReplayLoadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!Loading(g) && states->ticks > kLeastLoadTicks) {
    FinishLoad(g, dispatcher);
    states->phase = 1;
    SetUpStage(g, states);
    Post(dispatcher, RaceMessage::kCountdownStart);
    FinishLoadingScreen(g);
    return;
  }
  states->ticks = states->ticks + 1;
  if (states->ticks >= kLoadingScreenTicks) {
    RunLoadingScreen(g);
  }
}

void RollingStartTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  if ((Flags() & RaceFlags::kStarted) == 0) {
    Post(dispatcher, RaceMessage::kLoaded);
    Flags() |= RaceFlags::kStarted;
  }
  Flags() |= RaceFlags::kFlag2000;
  Flags() |= RaceFlags::kFlag4000;
  g.Call(sub_8216F838, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::Refresh
  g.Call(sub_82164188, states, 1u);                          // RaceStart::PlaceRolling
  Post(dispatcher, RaceMessage::kRollingLoad);
  states->phase = 0;
}

// Waits while a human car is on a slice SliceTest holds.
void FreeStartTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->ticks > kFreeStartTicks) {
    const int32_t count = RacerCount(g);
    bool hold = false;
    for (int32_t index = 0; index < count; index++) {
      const Vehicle* vehicle = VehicleGet(uint32_t(index));
      if (vehicle == nullptr || (vehicle->in_world & 0x81) == 0) {
        continue;
      }
      const Place place{int16_t(vehicle->route_position.section),
                        int16_t(vehicle->route_position.slice)};
      if (track_route::SliceTest(TheRoute(), &place)) {
        hold = true;
        break;
      }
    }
    if (!hold && FadesDone()) {
      Post(dispatcher, RaceMessage::kFreeRun);
      return;
    }
  }
  states->ticks = states->ticks + 1;
}

void AfterReplayTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (states->phase == 0) {
    FadeOut(g);
    states->phase = 1;
  } else if (states->phase == 1) {
    if (FadesDone()) {
      Post(dispatcher, RaceMessage::kLoaded);
      Flags() |= RaceFlags::kStarted;
      states->phase = 2;
    }
  } else if (states->phase == 2) {
    g.Call(sub_82104A08);
    Flags() &= ~RaceFlags::kReplay;
    Flags() &= ~RaceFlags::kHudShown;
    Flags() &= ~RaceFlags::kInputReplayed;
    Post(dispatcher, RaceMessage::kAfterReplayDone);
  }
}

void ReplaySetUpTick(Guest& g, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  Flags() &= ~RaceFlags::kFlag2000;
  Flags() &= ~RaceFlags::kFlag4000;
  Flags() |= RaceFlags::kReplay;
  Flags() |= RaceFlags::kInputReplayed;
  if (TheRaceData()->play_mode != kReplayMode) {
    g.Call(sub_82104FD8);  // RaceReplay::SaveEnd
  }
  Post(dispatcher, RaceMessage::kLoaded);
  Flags() |= RaceFlags::kStarted;
  g.Call(sub_82104868);
  Post(dispatcher, RaceMessage::kReplayStart);
}

// State 19 (play mode 5).
void ReplayModeTick(Guest& g, MessageDispatcher* dispatcher) {
  Flags() |= RaceFlags::kReplay;
  Flags() |= RaceFlags::kInputReplayed;
  g.Call(sub_82104868);
  Post(dispatcher, RaceMessage::kReplayStart);
}

void PlaceRacers(Guest& g, RaceStates* states, uint32_t first, uint32_t second) {
  g.Call(sub_82163CC8, states, first, second);                // RaceStart::Place
  g.Call(sub_8216FD10, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::ListRacers
}

// State 21. From kSettleTicks on, the racers are put back at the start in
// five steps. Two-player races run the original: their system link messages
// carry stack words it never writes.
void StandingStartTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!RacersNear(g)) {
    Post(dispatcher, RaceMessage::kCalledOff);
    g.Call(sub_82138BF0);  // AiDrivers::ClearAll
    return;
  }
  if (states->ticks >= kSettleTicks) {
    switch (uint32_t(states->phase)) {
      case 0:
        FadeOut(g);
        states->phase = 1;
        [[fallthrough]];
      case 1:
        if (!FadesDone()) {
          return;
        }
        Post(dispatcher, RaceMessage::kLoaded);
        Flags() |= RaceFlags::kStarted;
        Flags() |= RaceFlags::kFlag2000;
        Flags() |= RaceFlags::kFlag4000;
        g.Call(sub_8216F838, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::Refresh
        states->phase = 2;
        return;
      case 2:
        PlaceRacers(g, states, 1, 0);
        states->phase = 3;
        return;
      case 3:
        Post(dispatcher, RaceMessage::kLoaded);
        Flags() &= ~RaceFlags::kStarted;
        Post(dispatcher, RaceMessage::kLoadingDone);
        Flags() &= ~RaceFlags::kFlag2000;
        Flags() &= ~RaceFlags::kFlag4000;
        FadeIn(g);
        states->phase = 4;
        return;
      case 4:
        states->ticks = 0;
        states->phase = 0;
        states->still_ticks = 0;
        states->unknown_9632 = 0;
        return;
      default:
        return;
    }
  }
  if (!RacersClose(g)) {
    states->ticks = kSettleTicks;
  } else {
    states->ticks = states->ticks + 1;
  }
  {
    // Kept from the original's two-player test.
    guest::StackFrame frame(g.ctx, 2816);
    g.Call(sub_820FFED8, frame.Local(80), StagesAddress(), -1);  // Stages::Copy
  }
  if (states->settled == 0) {
    if (!RacersStill(g, &states->still_ticks) || !FadesDone()) {
      return;
    }
    if (g.Call(sub_82139898) == 0) {  // AiDrivers::AllSettled
      return;
    }
    states->settled = 1;
    Flags() &= ~RaceFlags::kSettling;
    return;
  }
  if (states->settle_ticks > kSettleTicks) {
    // Too long: ask for the sign-in prompt, once.
    if (*At<u32_be>(kSignInState) == 0) {
      *At<u32_be>(kSignInState) = 1;
      *At<u32_be>(kSignInReason) = 6;
    }
    return;
  }
  Post(dispatcher, RaceMessage::kCountdownStart);
  states->still_ticks = 0;
  states->unknown_9632 = 0;
  states->ticks = 0;
  states->settled = 0;
  states->settle_ticks = 0;
  g.Call(sub_82138BF0);  // AiDrivers::ClearAll
}

// State 16. A career uses a rolling start on day 1 or with a listed racer.
void StageLoadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!CarsLoaded(g)) {
    return;
  }
  if (TheRaceData()->play_mode == game::RaceData::kPlayCareer) {
    const SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    const int32_t day = save->day;
    if ((day <= 999 && day == 1) || states->progress->records[0] != -1) {
      Post(dispatcher, RaceMessage::kRollingStart);
      return;
    }
  }
  if (states->phase == 1) {
    if (FadesDone()) {
      Post(dispatcher, RaceMessage::kStandingStart);
      states->ticks = 0;
    }
    return;
  }
  if (states->phase != 0) {
    return;
  }
  if (!ScreenBlack()) {
    states->phase = 1;
    states->ticks = 0;
    return;
  }
  if (Loading(g) || states->ticks <= kLeastLoadTicks) {
    states->ticks = states->ticks + 1;
    if (states->ticks >= kLoadingScreenTicks) {
      RunLoadingScreen(g);
    }
    return;
  }
  FadeIn(g);
  if (Flags() & RaceFlags::kStarted) {
    Post(dispatcher, RaceMessage::kLoaded);
    Flags() &= ~RaceFlags::kStarted;
    Post(dispatcher, RaceMessage::kLoadingDone);
  }
  FinishLoadingScreen(g);
  guest::StackFrame frame(g.ctx, 224);
  const uint32_t stage = frame.Local(80);
  g.Call(sub_820FFED8, stage, StagesAddress(), -1);  // Stages::Copy
  if (TheRaceData()->play_mode == kTwoPlayers && At<Stage>(stage)->unknown_0 != 1) {
    // The dispatcher is a member of the race mode; find its camera from it.
    const uint32_t race_mode = dispatcher != nullptr ? AddressOf(dispatcher) - kDispatcherInRaceMode : 0;
    const Viewports* viewports = At<Viewports>(*At<u32_be>(kViewports));
    g.Call(sub_82157188, race_mode + kCameraInRaceMode,
           uint32_t(viewports->players[0]->mode));  // RaceCamera::SetMode
  }
  states->phase = 1;
  states->ticks = 0;
}

// State 11.
void RollingLoadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  switch (uint32_t(states->phase)) {
    case 0:
      if (Loading(g) || states->ticks <= kLeastLoadTicks) {
        states->ticks = states->ticks + 1;
        if (states->ticks >= kLoadingScreenTicks) {
          RunLoadingScreen(g);
        }
        return;
      }
      Post(dispatcher, RaceMessage::kRollingStart2);
      Post(dispatcher, RaceMessage::kLoaded);
      Flags() &= ~RaceFlags::kStarted;
      Post(dispatcher, RaceMessage::kLoadingDone);
      g.Call(sub_82138AB0);  // AiDrivers::StartGroup
      states->phase = 1;
      FinishLoadingScreen(g);
      states->ticks = 0;
      return;
    case 1:
      states->ticks = states->ticks + 1;
      if (Flags() & RaceFlags::kSettling) {
        Flags() &= ~RaceFlags::kSettling;
        states->phase = 2;
        states->ticks = 0;
      }
      return;
    case 2: {
      if (!FadesDone()) {
        return;
      }
      Post(dispatcher, RaceMessage::kLoaded);
      Flags() |= RaceFlags::kStarted;
      PlaceRacers(g, states, 1, 0);
      guest::StackFrame frame(g.ctx, 224);
      const uint32_t stage = frame.Local(80);
      g.Call(sub_820FFED8, stage, StagesAddress(), -1);  // Stages::Copy
      if (At<Stage>(stage)->unknown_0 != 3) {
        Flags() &= ~RaceFlags::kFlag2000;
      }
      Flags() &= ~RaceFlags::kFlag4000;
      g.Call(sub_82138BF0);  // AiDrivers::ClearAll
      Post(dispatcher, RaceMessage::kRollingLoaded);
      Post(dispatcher, RaceMessage::kSetUpStage);
      states->phase = 0;
      return;
    }
    default:
      return;
  }
}

// State 14.
void RollingReloadTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  switch (uint32_t(states->phase)) {
    case 0:
      if (Loading(g) || states->ticks <= kLeastLoadTicks || !CarsLoaded(g)) {
        states->ticks = states->ticks + 1;
        if (states->ticks >= kLoadingScreenTicks) {
          RunLoadingScreen(g);
        }
        return;
      }
      Post(dispatcher, RaceMessage::kLoaded);
      Flags() &= ~RaceFlags::kStarted;
      Post(dispatcher, RaceMessage::kLoadingDone);
      Post(dispatcher, RaceMessage::kRollingStart2);
      Post(dispatcher, RaceMessage::kRollingReloaded);
      states->ticks = 0;
      states->phase = 1;
      FinishLoadingScreen(g);
      return;
    case 1:
      if (Flags() & RaceFlags::kSettling) {
        Flags() &= ~RaceFlags::kSettling;
        states->phase = 2;
      } else {
        states->ticks = states->ticks + 1;
      }
      return;
    case 2:
      if (!FadesDone()) {
        return;
      }
      Post(dispatcher, RaceMessage::kRollingLoaded);
      Post(dispatcher, RaceMessage::kLoaded);
      Flags() |= RaceFlags::kStarted;
      PlaceRacers(g, states, 1, 1);
      Flags() &= ~RaceFlags::kFlag2000;
      Flags() &= ~RaceFlags::kFlag4000;
      Post(dispatcher, RaceMessage::kRollingGo);
      states->phase = 0;
      return;
    default:
      return;
  }
}

// State 13: the last stage's item adds its rivals behind the player's car.
void NextStageTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  Post(dispatcher, RaceMessage::kLoaded);
  Flags() |= RaceFlags::kStarted;
  Flags() |= RaceFlags::kFlag2000;
  Flags() |= RaceFlags::kFlag4000;
  RaceData* race = TheRaceData();
  const uint32_t current = At<Stages>(StagesAddress())->unknown_804;
  const ItemRecord* item = At<ItemRecord>(g.Call(sub_821172E0, int32_t(states->progress->records[0])));  // DataTables::Item
  const RaceRacer* player = PlayerRacer(g);
  race_setup::StagesSetWord4(At<Stages>(StagesAddress()), 0, int32_t(current));
  for (int k = 0; k < 3; k++) {
    const int32_t id = item->rivals[k];
    if (id == -1) {
      break;
    }
    const int32_t index = int32_t(g.Call(sub_820FFB48, &race->racers, id));  // Racers::IndexOf
    g.Call(sub_820FFC08, StagesAddress(), index, 2u, current);  // Stages::AddRacer
    RaceRacer* racer = RacerAt(g.Call(sub_8216E450, index));  // RaceManager::EntryOfRecord
    racer->flags = (racer->flags & ~RacerFlags::kRestart) | 0x2410u;
    racer->place.section = player->place.section;
    racer->place.slice = player->place.slice;
    g.Call(sub_8216EDC0, &racer->place, int32_t(int16_t(-20 - 2 * k)),
           int32_t(item->location));  // RoutePosition::StepToMainRoad
    RacerRecord* record = const_cast<RacerRecord*>(RecordAt(racer->record));
    if (record != nullptr) {
      racer->flags |= RacerFlags::kHeld;
      record->start.section = int16_t(racer->place.section);
      record->start.slice = racer->place.slice;
    }
  }
  g.Call(sub_8216F838, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::Refresh
  g.Call(sub_82164188, states, 1u);                          // RaceStart::PlaceRolling
  g.Call(sub_8216FD10, uint32_t(*At<u32_be>(kRaceRacers)));  // RaceManager::ListRacers
  states->phase = 2;
  Post(dispatcher, RaceMessage::kNextStageSet);
}

// State 34: ends on start/accept from an unblocked mapper, or after kDemoTicks.
void DemoTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  const u32_be* indexes = At<u32_be>(kPlayerEntryIndex);
  MapperEntry* players[kPlayers];
  for (int p = 0; p < kPlayers; p++) {
    players[p] = guest::Element<MapperEntry>(kMapperEntries, indexes[p]);
  }
  bool pressed = false;
  for (int p = 0; p < kPlayers && !pressed; p++) {
    for (uint32_t action : {kDemoStartAction, uint32_t(kMenuAccept)}) {
      if (players[p]->blocked != 1 &&
          (g.CallVirtual(At<u32_be>(players[p]->mapper), kMapperPressedSlot, action) & 0xFF) != 0) {
        pressed = true;
        break;
      }
    }
  }
  if (!pressed && states->ticks < kDemoTicks) {
    states->ticks = states->ticks + 1;
    return;
  }
  states->ticks = 0;
  FadeOut(g);
  Post(dispatcher, RaceMessage::kEnd);
}

void FreeRunTick(Guest& g, RaceStates* states, MessageDispatcher* dispatcher) {
  if (TheRaceData()->race_mode == kFreeRunLinks) {
    LinkTick(g, states, dispatcher);
  }
}

// --- RaceStates::Init transitions ---

namespace handler {

// Handler guest addresses (native in this file unless marked).
constexpr uint32_t kOnRollingStart = 0x82161170;  // RaceStates::OnRollingStart
constexpr uint32_t kShowLoading = 0x821611D0;  // RaceStates::ShowLoading
constexpr uint32_t kShowLoadingFromStart = 0x821611F8;  // RaceStates::ShowLoadingFromStart
constexpr uint32_t kClearStep = 0x82161218;  // RaceStates::ClearStep
constexpr uint32_t kOnQuit2 = 0x82161228;  // RaceStates::OnQuit2
constexpr uint32_t kOnQuit = 0x82161238;  // RaceStates::OnQuit
constexpr uint32_t kFadeInFree = 0x82161248;  // RaceStates::FadeInFree
constexpr uint32_t kFadeOut = 0x82161278;  // RaceStates::FadeOut
constexpr uint32_t kQuitFree = 0x82161298;  // RaceStates::QuitFree
constexpr uint32_t kStartDemo = 0x821612C0;  // RaceStates::StartDemo
constexpr uint32_t kUnload = 0x821617F0;  // RaceStates::Unload
constexpr uint32_t kOnStandingStart = 0x82162280;  // RaceStates::OnStandingStart
constexpr uint32_t kOnCountdown = 0x821622B0;  // RaceStates::OnCountdown
constexpr uint32_t kOnGo = 0x82162328;  // RaceStates::OnGo
constexpr uint32_t kOnRaceEnd = 0x821623A8;  // RaceStates::OnRaceEnd
constexpr uint32_t kOnStageEnd = 0x821625D0;  // RaceStates::OnStageEnd
constexpr uint32_t kClearRaceFlags = 0x82162610;  // RaceStates::ClearRaceFlags
constexpr uint32_t kOnReplay = 0x82162680;  // RaceStates::OnReplay
constexpr uint32_t kOnReplayStart = 0x821626F0;  // RaceStates::OnReplayStart
constexpr uint32_t kBegin = 0x82162C90;  // RaceStates::Begin
constexpr uint32_t kSetUpStage = 0x821633C8;  // RaceStates::SetUpStage
constexpr uint32_t kAbortTick = 0x82164498;  // RaceStates::AbortTick
constexpr uint32_t kStageLoadTick = 0x821649E8;  // RaceStates::StageLoadTick
constexpr uint32_t kRollingStartTick = 0x82164CE8;  // RaceStates::RollingStartTick
constexpr uint32_t kRollingLoadTick = 0x82164E30;  // RaceStates::RollingLoadTick
constexpr uint32_t kStandingLoadTick = 0x82165188;  // RaceStates::StandingLoadTick
constexpr uint32_t kCountdownTick = 0x82165338;  // RaceStates::CountdownTick
constexpr uint32_t kRaceTick = 0x821654A8;  // RaceStates::RaceTick
constexpr uint32_t kAfterRaceTick = 0x82165808;  // RaceStates::AfterRaceTick
constexpr uint32_t kAfterReplayTick = 0x821658D8;  // RaceStates::AfterReplayTick
constexpr uint32_t kMenuLoadTick = 0x82165A78;  // RaceStates::MenuLoadTick
constexpr uint32_t kNextStageTick = 0x82165C20;  // RaceStates::NextStageTick
constexpr uint32_t kRollingReloadTick = 0x82165EB0;  // RaceStates::RollingReloadTick
constexpr uint32_t kStageReloadTick = 0x82166240;  // RaceStates::StageReloadTick
constexpr uint32_t kQuitTick = 0x82166398;  // RaceStates::QuitTick
constexpr uint32_t kCalledOffTick = 0x821664B8;  // RaceStates::CalledOffTick
constexpr uint32_t kReplaySetUpTick = 0x821665A0;  // RaceStates::ReplaySetUpTick
constexpr uint32_t kReplayModeTick = 0x821666F0;  // RaceStates::ReplayModeTick
constexpr uint32_t kReplayLoadTick = 0x821667A8;  // RaceStates::ReplayLoadTick
constexpr uint32_t kEndWhenFaded = 0x82166940;  // RaceStates::EndWhenFaded
constexpr uint32_t kOnWorldLoaded = 0x821669A8;  // RaceStates::OnWorldLoaded
constexpr uint32_t kFreeStartTick = 0x82166A80;  // RaceStates::FreeStartTick
constexpr uint32_t kState31Tick = 0x82166B80;  // sub_82166B80 (recompiled, not named yet)
constexpr uint32_t kOnContinue = 0x82166E50;  // RaceStates::OnContinue
constexpr uint32_t kDemoTick = 0x82166EC8;  // RaceStates::DemoTick
constexpr uint32_t kFreeRunTick = 0x82167128;  // RaceStates::FreeRunTick
constexpr uint32_t kStandingStartTick = 0x82167160;  // RaceStates::StandingStartTick

}  // namespace handler

constexpr Transition kTransitions[] = {
    {RaceState::kStart, RaceMessage::kTick, handler::kBegin, RaceState::kWaiting},
    {RaceState::kWaiting, RaceMessage::kCourseDrawn, handler::kOnWorldLoaded, RaceState::kStay},
    {RaceState::kWaiting, RaceMessage::kStageLoad, handler::kSetUpStage, RaceState::kStageLoad},
    {RaceState::kWaiting, RaceMessage::kFreeStart, handler::kFadeInFree, RaceState::kFreeStart},
    {RaceState::kWaiting, RaceMessage::kReplayAgain, handler::kOnQuit, RaceState::kReplayMode},
    {RaceState::kWaiting, RaceMessage::kDemoStart, handler::kStartDemo, RaceState::kDemo},
    {RaceState::kDemo, RaceMessage::kTick, handler::kDemoTick, RaceState::kStay},
    {RaceState::kDemo, RaceMessage::kEnd, Transition::kNoHandler, RaceState::kEnding},
    {RaceState::kFreeStart, RaceMessage::kTick, handler::kFreeStartTick, RaceState::kStay},
    {RaceState::kFreeStart, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kFreeRun, RaceMessage::kTick, handler::kFreeRunTick, RaceState::kStay},
    {RaceState::kFreeRun, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kPaused},
    {RaceState::kFreeRun, RaceMessage::kStageLoad, handler::kSetUpStage, RaceState::kStageLoad},
    {RaceState::kFreeRun, RaceMessage::kFreeRunEvent, handler::kQuitFree, RaceState::kQuitFree},
    {RaceState::kFreeRun, RaceMessage::kCalledOff, handler::kClearRaceFlags, RaceState::kCalledOff},
    {RaceState::kQuitFree, RaceMessage::kTick, handler::kEndWhenFaded, RaceState::kStay},
    {RaceState::kQuitFree, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kPaused, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kPaused, RaceMessage::kEnd, handler::kFadeOut, RaceState::kEnding},
    {RaceState::kEnding, RaceMessage::kTick, handler::kEndWhenFaded, RaceState::kStay},
    {RaceState::kEnding, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kStageLoad, RaceMessage::kTick, handler::kStageLoadTick, RaceState::kStay},
    {RaceState::kStageLoad, RaceMessage::kRollingStart, handler::kOnRollingStart, RaceState::kRollingStart},
    {RaceState::kStageLoad, RaceMessage::kStandingStart, handler::kOnStandingStart, RaceState::kStandingStart},
    {RaceState::kStageLoad, RaceMessage::kCalledOff, handler::kClearRaceFlags, RaceState::kCalledOff},
    {RaceState::kCalledOff, RaceMessage::kTick, handler::kCalledOffTick, RaceState::kStay},
    {RaceState::kCalledOff, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kCalledOff, RaceMessage::kEnd, handler::kFadeOut, RaceState::kEnding},
    {RaceState::kRollingStart, RaceMessage::kTick, handler::kRollingStartTick, RaceState::kStay},
    {RaceState::kRollingStart, RaceMessage::kRollingLoad, handler::kShowLoading, RaceState::kRollingLoad},
    {RaceState::kRollingLoad, RaceMessage::kTick, handler::kRollingLoadTick, RaceState::kStay},
    {RaceState::kRollingLoad, RaceMessage::kSetUpStage, handler::kShowLoading, RaceState::kStandingLoad},
    {RaceState::kStandingLoad, RaceMessage::kTick, handler::kStandingLoadTick, RaceState::kStay},
    {RaceState::kStandingLoad, RaceMessage::kStandingStart, handler::kOnStandingStart, RaceState::kStandingStart},
    {RaceState::kStandingStart, RaceMessage::kTick, handler::kStandingStartTick, RaceState::kStay},
    {RaceState::kStandingStart, RaceMessage::kCountdownStart, handler::kOnCountdown, RaceState::kCountdown},
    {RaceState::kStandingStart, RaceMessage::kCalledOff, handler::kClearRaceFlags, RaceState::kCalledOff},
    {RaceState::kCountdown, RaceMessage::kTick, handler::kCountdownTick, RaceState::kStay},
    {RaceState::kCountdown, RaceMessage::kCountdownDone, handler::kOnGo, RaceState::kRace},
    {RaceState::kCountdown, RaceMessage::kCalledOff, handler::kClearRaceFlags, RaceState::kCalledOff},
    {RaceState::kRace, RaceMessage::kTick, handler::kRaceTick, RaceState::kStay},
    {RaceState::kRace, RaceMessage::kRaceOver, handler::kOnRaceEnd, RaceState::kAfterRace},
    {RaceState::kRace, RaceMessage::kStageEnd, handler::kOnStageEnd, RaceState::kNextStage},
    {RaceState::kRace, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kRacePaused},
    {RaceState::kRace, RaceMessage::kMessage58, Transition::kNoHandler, RaceState::kRacePaused},
    {RaceState::kRacePaused, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kRace},
    {RaceState::kRacePaused, RaceMessage::kMessage58, Transition::kNoHandler, RaceState::kRace},
    {RaceState::kRacePaused, RaceMessage::kQuit, handler::kClearStep, RaceState::kQuit},
    {RaceState::kRacePaused, RaceMessage::kQuit2, handler::kOnQuit2, RaceState::kQuit},
    {RaceState::kRacePaused, RaceMessage::kEnd, handler::kFadeOut, RaceState::kEnding},
    {RaceState::kRacePaused, RaceMessage::kMessage45, handler::kFadeOut, RaceState::kAborting},
    {RaceState::kQuit, RaceMessage::kTick, handler::kQuitTick, RaceState::kStay},
    {RaceState::kQuit, RaceMessage::kAfterReplay, handler::kOnQuit, RaceState::kAfterReplay},
    {RaceState::kQuit, RaceMessage::kRaceOver, handler::kOnRaceEnd, RaceState::kAfterRace},
    {RaceState::kQuit, RaceMessage::kEnd, handler::kFadeOut, RaceState::kEnding},
    {RaceState::kNextStage, RaceMessage::kTick, handler::kNextStageTick, RaceState::kStay},
    {RaceState::kNextStage, RaceMessage::kNextStageSet, handler::kShowLoadingFromStart, RaceState::kRollingReload},
    {RaceState::kRollingReload, RaceMessage::kTick, handler::kRollingReloadTick, RaceState::kStay},
    {RaceState::kRollingReload, RaceMessage::kRollingGo, handler::kShowLoadingFromStart, RaceState::kStageReload},
    {RaceState::kStageReload, RaceMessage::kTick, handler::kStageReloadTick, RaceState::kStay},
    {RaceState::kStageReload, RaceMessage::kStageLoad, handler::kSetUpStage, RaceState::kStageLoad},
    {RaceState::kAfterRace, RaceMessage::kTick, handler::kAfterRaceTick, RaceState::kStay},
    {RaceState::kAfterRace, RaceMessage::kReplayAgain, handler::kOnReplay, RaceState::kReplaySetUp},
    {RaceState::kAfterRace, RaceMessage::kAfterReplay, handler::kOnQuit, RaceState::kAfterReplay},
    {RaceState::kAfterRace, RaceMessage::kAfterRaceMenu, handler::kShowLoadingFromStart, RaceState::kAfterRaceMenu},
    {RaceState::kAfterReplay, RaceMessage::kTick, handler::kAfterReplayTick, RaceState::kStay},
    {RaceState::kAfterReplay, RaceMessage::kAfterReplayDone, handler::kShowLoadingFromStart, RaceState::kMenuLoad},
    {RaceState::kMenuLoad, RaceMessage::kTick, handler::kMenuLoadTick, RaceState::kStay},
    {RaceState::kMenuLoad, RaceMessage::kAfterRaceMenu, handler::kOnQuit, RaceState::kAfterRaceMenu},
    {RaceState::kAfterRaceMenu, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kAfterRaceMenu, RaceMessage::kContinue, handler::kOnContinue, RaceState::kStay},
    {RaceState::kAfterRaceMenu, RaceMessage::kReplayAgain, handler::kOnReplay, RaceState::kReplaySetUp},
    {RaceState::kAfterRaceMenu, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kFreeRun},
    {RaceState::kAfterRaceMenu, RaceMessage::kNextStage, handler::kFadeOut, RaceState::kState31},
    {RaceState::kAfterRaceMenu, RaceMessage::kEnd, handler::kFadeOut, RaceState::kEnding},
    {RaceState::kAfterRaceMenu, RaceMessage::kMessage45, handler::kFadeOut, RaceState::kAborting},
    {RaceState::kState31, RaceMessage::kTick, handler::kState31Tick, RaceState::kStay},
    {RaceState::kState31, RaceMessage::kStageLoad, handler::kSetUpStage, RaceState::kStageLoad},
    {RaceState::kReplaySetUp, RaceMessage::kTick, handler::kReplaySetUpTick, RaceState::kStay},
    {RaceState::kReplaySetUp, RaceMessage::kReplayStart, handler::kOnReplayStart, RaceState::kReplayLoad},
    {RaceState::kReplayMode, RaceMessage::kTick, handler::kReplayModeTick, RaceState::kStay},
    {RaceState::kReplayMode, RaceMessage::kReplayStart, handler::kOnReplayStart, RaceState::kReplayLoad},
    {RaceState::kReplayLoad, RaceMessage::kTick, handler::kReplayLoadTick, RaceState::kStay},
    {RaceState::kReplayLoad, RaceMessage::kCountdownStart, handler::kOnCountdown, RaceState::kCountdown},
    {RaceState::kAborting, RaceMessage::kTick, handler::kAbortTick, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kDone, handler::kUnload, RaceState::kUnloaded},
};

// RaceStates::Init
void Init(Guest& g, RaceStates* states) {
  CreateProgress(g);
  states->progress = At<RaceProgress>(*At<u32_be>(kRaceProgress));
  ResetProgress(g, states->progress);
  states->machine.state = RaceState::kStart;
  AddTransitions(&states->machine, AddressOf(states), kTransitions);
}

}  // namespace game::race_states

// --- Overrides ---

namespace {

using game::MessageDispatcher;
using game::RaceStates;
using guest::At;
using guest::Guest;
namespace rs = game::race_states;

RaceStates* States(PPCContext& ctx) { return At<RaceStates>(ctx.r3.u32); }
MessageDispatcher* Dispatcher(PPCContext& ctx) { return At<MessageDispatcher>(ctx.r4.u32); }

}  // namespace

#define SBX_RACE_STATES_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!SBX_GET(native_race_states)) {  \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// RaceStates::CarsLoaded
extern "C" REX_FUNC(sub_821610C0) {
  SBX_RACE_STATES_FALLBACK(sub_821610C0)
  ctx.r3.u64 = rs::CarsLoaded(g) ? 1 : 0;
}

// RaceStates::Init
extern "C" REX_FUNC(sub_821677B8) {
  SBX_RACE_STATES_FALLBACK(sub_821677B8)
  rs::Init(g, States(ctx));
}

// Handlers: r3 the race states, r4 the dispatcher.
extern "C" REX_FUNC(sub_82161218) {
  SBX_RACE_STATES_FALLBACK(sub_82161218)
  rs::ClearStep(States(ctx));
}
extern "C" REX_FUNC(sub_82161238) {
  SBX_RACE_STATES_FALLBACK(sub_82161238)
  rs::OnQuit(States(ctx));
}
extern "C" REX_FUNC(sub_82161228) {
  SBX_RACE_STATES_FALLBACK(sub_82161228)
  rs::OnQuit2(States(ctx));
}
extern "C" REX_FUNC(sub_82161248) {
  SBX_RACE_STATES_FALLBACK(sub_82161248)
  rs::FadeInFree(g, States(ctx));
}
extern "C" REX_FUNC(sub_82161278) {  // RaceStates::FadeOut
  SBX_RACE_STATES_FALLBACK(sub_82161278)
  rs::FadeOut(g);
}
extern "C" REX_FUNC(sub_821617F0) {
  SBX_RACE_STATES_FALLBACK(sub_821617F0)
  rs::Unload(g);
}
extern "C" REX_FUNC(sub_82162280) {
  SBX_RACE_STATES_FALLBACK(sub_82162280)
  rs::OnStandingStart(g, States(ctx));
}
extern "C" REX_FUNC(sub_82162C90) {
  SBX_RACE_STATES_FALLBACK(sub_82162C90)
  rs::Begin(g, States(ctx));
}
extern "C" REX_FUNC(sub_82161170) {
  SBX_RACE_STATES_FALLBACK(sub_82161170)
  rs::OnRollingStart(g, States(ctx));
}
extern "C" REX_FUNC(sub_821611D0) {
  SBX_RACE_STATES_FALLBACK(sub_821611D0)
  rs::ShowLoading(g, States(ctx));
}
extern "C" REX_FUNC(sub_821611F8) {
  SBX_RACE_STATES_FALLBACK(sub_821611F8)
  rs::ShowLoadingFromStart(g, States(ctx));
}
extern "C" REX_FUNC(sub_82161298) {
  SBX_RACE_STATES_FALLBACK(sub_82161298)
  rs::QuitFree(g, States(ctx));
}
extern "C" REX_FUNC(sub_821612C0) {
  SBX_RACE_STATES_FALLBACK(sub_821612C0)
  rs::StartDemo(g, States(ctx));
}
extern "C" REX_FUNC(sub_821622B0) {
  SBX_RACE_STATES_FALLBACK(sub_821622B0)
  rs::OnCountdown(g, States(ctx));
}
extern "C" REX_FUNC(sub_82162328) {
  SBX_RACE_STATES_FALLBACK(sub_82162328)
  rs::OnGo(g, States(ctx));
}
extern "C" REX_FUNC(sub_821625D0) {
  SBX_RACE_STATES_FALLBACK(sub_821625D0)
  rs::OnStageEnd(g, States(ctx));
}
extern "C" REX_FUNC(sub_82162610) {
  SBX_RACE_STATES_FALLBACK(sub_82162610)
  rs::ClearRaceFlags();
}
extern "C" REX_FUNC(sub_82162680) {
  SBX_RACE_STATES_FALLBACK(sub_82162680)
  rs::OnReplay(g, States(ctx));
}
extern "C" REX_FUNC(sub_821626F0) {
  SBX_RACE_STATES_FALLBACK(sub_821626F0)
  rs::OnReplayStart(g, States(ctx));
}
extern "C" REX_FUNC(sub_82166E50) {
  SBX_RACE_STATES_FALLBACK(sub_82166E50)
  rs::OnContinue(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821669A8) {
  SBX_RACE_STATES_FALLBACK(sub_821669A8)
  rs::OnWorldLoaded(g, Dispatcher(ctx));
}

// Ticks: r3 the race states, r4 the dispatcher.
extern "C" REX_FUNC(sub_82164498) {
  SBX_RACE_STATES_FALLBACK(sub_82164498)
  rs::AbortTick(States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82166940) {
  SBX_RACE_STATES_FALLBACK(sub_82166940)
  rs::EndWhenFaded(Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165808) {
  SBX_RACE_STATES_FALLBACK(sub_82165808)
  rs::AfterRaceTick(States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82166398) {
  SBX_RACE_STATES_FALLBACK(sub_82166398)
  rs::QuitTick(States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821664B8) {
  SBX_RACE_STATES_FALLBACK(sub_821664B8)
  rs::CalledOffTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165338) {
  SBX_RACE_STATES_FALLBACK(sub_82165338)
  rs::CountdownTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821654A8) {
  SBX_RACE_STATES_FALLBACK(sub_821654A8)
  rs::RaceTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165188) {
  SBX_RACE_STATES_FALLBACK(sub_82165188)
  rs::StandingLoadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165A78) {
  SBX_RACE_STATES_FALLBACK(sub_82165A78)
  rs::MenuLoadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82166240) {
  SBX_RACE_STATES_FALLBACK(sub_82166240)
  rs::StageReloadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821667A8) {
  SBX_RACE_STATES_FALLBACK(sub_821667A8)
  rs::ReplayLoadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82164CE8) {
  SBX_RACE_STATES_FALLBACK(sub_82164CE8)
  rs::RollingStartTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82166A80) {
  SBX_RACE_STATES_FALLBACK(sub_82166A80)
  rs::FreeStartTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821658D8) {
  SBX_RACE_STATES_FALLBACK(sub_821658D8)
  rs::AfterReplayTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821665A0) {
  SBX_RACE_STATES_FALLBACK(sub_821665A0)
  rs::ReplaySetUpTick(g, Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821666F0) {
  SBX_RACE_STATES_FALLBACK(sub_821666F0)
  rs::ReplayModeTick(g, Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82167160) {
  SBX_RACE_STATES_FALLBACK(sub_82167160)
  if (At<game::RaceData>(*At<guest::u32_be>(game::kRaceData))->play_mode == 6) {
    __imp__sub_82167160(ctx, base);  // Two players: the original (see StandingStartTick).
    return;
  }
  rs::StandingStartTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_821649E8) {
  SBX_RACE_STATES_FALLBACK(sub_821649E8)
  rs::StageLoadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82164E30) {
  SBX_RACE_STATES_FALLBACK(sub_82164E30)
  rs::RollingLoadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165EB0) {
  SBX_RACE_STATES_FALLBACK(sub_82165EB0)
  rs::RollingReloadTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82165C20) {
  SBX_RACE_STATES_FALLBACK(sub_82165C20)
  RaceStates* states = States(ctx);
  MessageDispatcher* dispatcher = Dispatcher(ctx);
  if (rs::PlayerRacer(g) == nullptr) {
    ctx.r3.u64 = guest::AddressOf(states);
    ctx.r4.u64 = guest::AddressOf(dispatcher);
    __imp__sub_82165C20(ctx, base);  // The original reads the place at address 8.
    return;
  }
  rs::NextStageTick(g, states, dispatcher);
}
extern "C" REX_FUNC(sub_82166EC8) {
  SBX_RACE_STATES_FALLBACK(sub_82166EC8)
  rs::DemoTick(g, States(ctx), Dispatcher(ctx));
}
// RaceStates::LinkTick
extern "C" REX_FUNC(sub_82164500) {
  SBX_RACE_STATES_FALLBACK(sub_82164500)
  rs::LinkTick(g, States(ctx), Dispatcher(ctx));
}
extern "C" REX_FUNC(sub_82167128) {
  SBX_RACE_STATES_FALLBACK(sub_82167128)
  rs::FreeRunTick(g, States(ctx), Dispatcher(ctx));
}

// RaceStates::NewStage: r4 the player's racer, r5 the rival's.
extern "C" REX_FUNC(sub_821613A8) {
  SBX_RACE_STATES_FALLBACK(sub_821613A8)
  ctx.r3.u64 = rs::NewStage(g, int32_t(ctx.r4.u32), int32_t(ctx.r5.u32)) ? 1 : 0;
}
// RaceStates::SetUpStage
extern "C" REX_FUNC(sub_821633C8) {
  SBX_RACE_STATES_FALLBACK(sub_821633C8)
  rs::SetUpStage(g, States(ctx));
}
// RaceStates::NextMessage
extern "C" REX_FUNC(sub_82162A20) {
  SBX_RACE_STATES_FALLBACK(sub_82162A20)
  ctx.r3.u64 = rs::NextMessage(g, States(ctx));
}

// RaceStates::RacersNear and RacersClose
extern "C" REX_FUNC(sub_82163958) {
  SBX_RACE_STATES_FALLBACK(sub_82163958)
  ctx.r3.u64 = rs::RacersNear(g) ? 1 : 0;
}
extern "C" REX_FUNC(sub_82163B20) {
  SBX_RACE_STATES_FALLBACK(sub_82163B20)
  ctx.r3.u64 = rs::RacersClose(g) ? 1 : 0;
}
// RaceStates::RacersStill: r3 the count of still ticks.
extern "C" REX_FUNC(sub_82162960) {
  SBX_RACE_STATES_FALLBACK(sub_82162960)
  ctx.r3.u64 = rs::RacersStill(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}
