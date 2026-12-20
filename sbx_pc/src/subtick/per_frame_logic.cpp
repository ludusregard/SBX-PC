// Game logic the game runs from Draw (or during Update along with drawing).
// On the 360 every Draw was a 30 Hz tick; each case here keeps it to once a
// tick on render-only passes without changing what's drawn. Anything that
// runs too fast or flickers only above 30 fps likely belongs here.

#include "base/settings.h"
#include "debug/frame_state_diff.h"
#include "game/course_scenery.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/location_screen.h"
#include "game/minimap.h"
#include "game/model_animation.h"
#include "game/part_draws.h"
#include "game/power_graph.h"
#include "game/race_camera.h"
#include "game/race_hud.h"
#include "game/race_overlays.h"
#include "game/sound_cues.h"
#include "game/sprites.h"
#include "game/stand_models.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "guest.h"
#include "subtick/car_transforms.h"
#include "subtick/frame_pacer.h"
#include "subtick/game_messages.h"
#include "subtick/per_frame_logic.h"
#include "subtick/ui_blend.h"
#include "subtick/ui_samples.h"
#include "base/log.h"


#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <format>

SBX_SETTING_DECLARE(bool, subtick);

SBX_SETTING_BOOL(log_race_overlays, false, "Logging", "Game",
                 "Race overlay updates and recordings.");

// Hidden on purpose, fixed at its default. To bring it back, restore these
// lines and SBX_GET it where its constant is used.
// SBX_SETTING_BOOL(redraw_rival_logo, true, "Game", "Fixes: Interpolation",
//                  "Draw the rival's logo in the rival intro cutscene on render-only passes "
//                  "too (the cutscene still steps once a tick)");
// Its constant, kRedrawRivalLogo, is in game_messages.cpp.

namespace {

bool RenderOnly() {
  return subtick::GameMessages_IsRenderOnlyPass();
}

// Calls whose animation state and drawing are one: on a render-only pass,
// replay the call from the object's state before the logic pass's same call,
// then put back the state after it. Calls are matched by object and order
// within the pass (an object can be drawn once per view). If the object
// changed since, or there was no such call, it runs from the current state,
// which is put back (`always_from_logic_pass` still uses the logic pass's
// before-state when there was a call).
class ReplayFromLogicPass {
 public:
  explicit ReplayFromLogicPass(uint32_t bytes, bool always_from_logic_pass = false)
      : bytes_(bytes), always_from_logic_pass_(always_from_logic_pass) {}

  // For the next Run on a render-only pass: skip a call the latest logic pass
  // didn't make.
  void SkipUnmatched(bool skip) { skip_unmatched_ = skip; }

  template <typename Call>
  void Run(uint8_t* base, uint32_t object, Call&& call) {
    Run(base, object, call, [] {});
  }

  // `prepare` runs on a render-only pass after the before-state is restored.
  template <typename Call, typename Prepare>
  void Run(uint8_t* base, uint32_t object, Call&& call, Prepare&& prepare) {
    uint64_t pass = subtick::GameMessages_PassNumber();
    if (pass != pass_) {
      pass_ = pass;
      occurrences_.clear();
    }
    Key key{object, occurrences_[object]++};
    uint8_t* state = base + object;
    const bool skip_unmatched = skip_unmatched_;
    skip_unmatched_ = false;
    if (!RenderOnly()) {
      States& states = states_[key];
      states.before.assign(state, state + bytes_);
      call();
      states.after.assign(state, state + bytes_);
      states.logic_pass = pass;
      return;
    }
    auto it = states_.find(key);
    if (skip_unmatched && (it == states_.end() ||
                           it->second.logic_pass != subtick::GameMessages_LastLogicPass())) {
      return;
    }
    if (it == states_.end() || it->second.after.size() != bytes_) {
      CallFromCurrentState(state, call);
      return;
    }
    if (std::memcmp(state, it->second.after.data(), bytes_) != 0) {
      if (always_from_logic_pass_) {
        current_.assign(state, state + bytes_);
        std::memcpy(state, it->second.before.data(), bytes_);
        prepare();
        call();
        std::memcpy(state, current_.data(), bytes_);
        return;
      }
      CallFromCurrentState(state, call);
      return;
    }
    std::memcpy(state, it->second.before.data(), bytes_);
    prepare();
    call();
    std::memcpy(state, it->second.after.data(), bytes_);
  }

 private:
  template <typename Call>
  void CallFromCurrentState(uint8_t* state, Call&& call) {
    current_.assign(state, state + bytes_);
    call();
    std::memcpy(state, current_.data(), bytes_);
  }

  struct Key {
    uint32_t object;
    int occurrence;
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key& k) const {
      return (size_t(k.object) << 8) ^ size_t(k.occurrence);
    }
  };
  struct States {
    std::vector<uint8_t> before, after;
    uint64_t logic_pass = ~0ull;
  };
  uint32_t bytes_;
  bool always_from_logic_pass_;
  bool skip_unmatched_ = false;
  uint64_t pass_ = ~0ull;
  std::unordered_map<Key, States, KeyHash> states_;
  std::unordered_map<uint32_t, int> occurrences_;
  std::vector<uint8_t> current_;
};

// UI movies' state: the furthest field used is ~+0x96C8.
ReplayFromLogicPass g_ui_movies(0xA000);
// Draw-only UI movie updates: matched only to skip those the logic pass
// didn't make.
ReplayFromLogicPass g_ui_movie_draws(0);
// The car's boost value (car+704), which the draw update lowers.
ReplayFromLogicPass g_boost(4);

constexpr uint32_t kPlayTimeFrames = 0x826B5870;
constexpr uint32_t kMinimapBlinkFrames = 0x826B5784;
constexpr uint32_t kMinimapBlinkPhase = 0x826B5788;
constexpr uint32_t kCameraPasses = 0x826AA8E0;
constexpr uint32_t kCameraPassesBytes = 21 * 592;
// Car::DrawUpdate's r3 is the car - 4288.
constexpr uint32_t kDrawUpdateBoostOffset = 4288 + 704;
constexpr uint32_t kDrawUpdateCarOffset = 4288;

std::vector<uint8_t> g_overlay_cameras;  // as of the logic pass's overlays update
constexpr uint32_t kCameraPassBytes = 592;  // pass 0, built for each frame

// The race overlays (sub_8215BE00).
constexpr uint32_t kOverlayCount = 25;
constexpr uint32_t kOverlayUpdateSlot = 4;
constexpr uint32_t kOverlayRecordSlot = 5;
uint32_t g_overlay_list = 0;
uint64_t g_overlay_tick = ~0ull;
bool g_overlay_paused = false;  // last saved by the paused recording

void ForEachOverlay(guest::Guest& g, uint32_t list, uint32_t slot) {
  for (uint32_t i = 0; i < kOverlayCount; i++) {
    uint32_t overlay = guest::LoadU32(g.base, list + 4 * i);
    if (overlay == 0) {
      continue;
    }
    g.CallVirtual(guest::At<void>(overlay), slot);
  }
}


}  // namespace

// BlinkTimers::Advance (sub_820DC5C8, from the car's draw): four frame counters
// for the flashing sprites above cars.
void subtick::PerFrameLogic_AdvanceBlinks(guest::Guest& g, uint32_t points) {
  if (RenderOnly()) {
    return;
  }
  game::LightPointsAdvanceBlinks(g, guest::At<game::LightPoints>(points));
}

extern "C" GUEST_FUNC(sub_820DC5C8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_AdvanceBlinks(g, ctx.r3.u32);
}

// TextureAnimations::Advance (sub_820F1038, from sub_820F5F48): the flipbook
// animations.
void subtick::PerFrameLogic_AdvanceTextureAnimations(guest::Guest& g, uint32_t set) {
  if (RenderOnly()) {
    return;
  }
  game::TextureAnimationsAdvance(guest::At<game::CourseSet>(set));
}

extern "C" GUEST_FUNC(sub_820F1038) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_AdvanceTextureAnimations(g, ctx.r3.u32);
}

// Minimap::Draw (sub_820F5610): after drawing, steps the blink clock (wraps
// after 4, then steps the phase). Both are put back on render-only passes.
void subtick::PerFrameLogic_DrawMinimap(guest::Guest& g, uint32_t manager, uint32_t pass) {
  uint8_t* base = g.base;
  game::SceneryManager* manager_object = guest::At<game::SceneryManager>(manager);
  game::SceneryDrawPass* pass_object = guest::At<game::SceneryDrawPass>(pass);
  if (!RenderOnly()) {
    game::MinimapDraw(g, manager_object, pass_object);
    return;
  }
  uint32_t frames = guest::LoadU32(base, kMinimapBlinkFrames);
  uint32_t phase = guest::LoadU32(base, kMinimapBlinkPhase);
  game::MinimapDraw(g, manager_object, pass_object);
  guest::StoreU32(base, kMinimapBlinkFrames, frames);
  guest::StoreU32(base, kMinimapBlinkPhase, phase);
}

extern "C" GUEST_FUNC(sub_820F5610) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawMinimap(g, ctx.r3.u32, ctx.r4.u32);
}

// Modes::Tick (sub_82107A38), from Draw every pass. It steps per call:
// - the play time frame counter (sub_82110928 reads it at 30 a second);
// - the screen fades (Fade::Update, sub_8209D250), two layers of fade-out and
//   fade-in counts. The race's forced exit waits for them (sub_82166940 posts
//   message 49 once all four are 0), and faster fades cut the race-end music
//   (bgm_tmp_08) short;
// - a countdown at 0x825F180C;
// - the action mappers' update (sub_8210B140, input.cpp).
// On render-only passes a step of one is put back (a fade the call starts is
// kept); the fade is still drawn every frame.
namespace {
constexpr uint32_t kFadeOutCounts = 0x82694DBC;  // 2 layers
constexpr uint32_t kFadeInCounts = 0x82694DC4;   // 2 layers
constexpr uint32_t kFrameCountdown = 0x825F180C;
constexpr std::array<uint32_t, 5> kPerTickCounts = {
    kFadeOutCounts, kFadeOutCounts + 4, kFadeInCounts, kFadeInCounts + 4, kFrameCountdown};
}  // namespace

extern "C" GUEST_FUNC(sub_82107A38) {
  GUEST_FUNC_PROLOGUE();
  bool render_only = RenderOnly();
  bool undo = render_only;
  if (undo) {
    guest::StoreU32(base, kPlayTimeFrames, guest::LoadU32(base, kPlayTimeFrames) - 1);
  }
  std::array<uint32_t, kPerTickCounts.size()> before{};
  if (render_only) {
    for (size_t i = 0; i < kPerTickCounts.size(); i++) {
      before[i] = guest::LoadU32(base, kPerTickCounts[i]);
    }
  }
  guest::Guest g(ctx, base);
  game::ModesTick(g, guest::At<game::Modes>(ctx.r3.u32), ctx.r4.u32);
  if (render_only) {
    for (size_t i = 0; i < kPerTickCounts.size(); i++) {
      if (guest::LoadU32(base, kPerTickCounts[i]) == before[i] - 1) {
        guest::StoreU32(base, kPerTickCounts[i], before[i]);
      }
    }
  }
}

// UI movies' adding animation tracks. A track writes one value into its node,
// outside the bytes the UI movie replay restores; descriptor byte +8 == 0
// adds instead of setting. Most nodes go back to the rest pose at the end of
// the update (UiMovie::RestorePose, sub_82119D50), so their adds must still
// run on render-only passes. Adds on values not put back would pile up (the
// pause sub-menus' arrow slid too far), so a logic pass notes which targets
// are put back, and render-only passes skip adds on the others.
//
// UiMovie::ApplyTrack (sub_82585C40): r3 = the node, r4 = the track (word +0
// a property id). Descriptor (from sub_82585560): entry id of a 12-byte table
// at 0x82973088, filled on first use (byte 0x82973080 set): +0 node offset,
// +4 type (0 float, 1 and 2 integer, 3+ write nothing), byte +8 set/add,
// byte +9 indirect. The word written is node + offset, plus, when indirect,
// 16 * ([node + 112] + 2 * ([track + 12] + 4)).
namespace {

constexpr uint32_t kTrackPropertiesReady = 0x82973080;
constexpr uint32_t kTrackProperties = 0x82973088;
constexpr uint32_t kTrackPropertyCount = 64;

struct AddedTarget {
  uint32_t target, before;
};
// Adding tracks' targets and before-values per nested UI movie update;
// null outside an update.
std::deque<std::vector<AddedTarget>> g_added_by_depth;
size_t g_update_depth = 0;
std::vector<AddedTarget>* g_added = nullptr;
// Targets of adding tracks the last logic pass's update put back.
std::unordered_set<uint32_t> g_put_back_targets;

// On a render-only pass (or a tick replay UI sample), the words tracks write
// and their before-values, put back in reverse order once the outermost
// update has drawn. RestorePose
// restores only some fields, so a write between ticks could stick (a slid
// row left mid-slide, a grayed-out tuning setting overwritten).
std::vector<AddedTarget> g_render_only_writes;

uint32_t TrackTarget(uint8_t* base, uint32_t node, uint32_t track, uint32_t descriptor) {
  uint32_t target = node + guest::LoadU32(base, descriptor);
  if (guest::LoadU8(base, descriptor + 9) != 0) {
    target += 16 * (guest::LoadU32(base, node + 112) + 2 * (guest::LoadU32(base, track + 12) + 4));
  }
  return target;
}

// End of a logic pass's update: a target is put back when it holds its value
// from before its first track (walked from the end, so that track decides).
void NotePutBackTargets(uint8_t* base, const std::vector<AddedTarget>& added) {
  for (auto it = added.rbegin(); it != added.rend(); ++it) {
    if (guest::LoadU32(base, it->target) == it->before) {
      g_put_back_targets.insert(it->target);
    } else {
      g_put_back_targets.erase(it->target);
    }
  }
}

}  // namespace

void subtick::PerFrameLogic_ApplyUiMovieTrack(guest::Guest& g, uint32_t node, uint32_t track,
                                              uint32_t from, uint32_t to, double t) {
  uint8_t* base = g.base;
  auto apply = [&] {
    game::UiMovieApplyTrack(g, guest::At<game::MovieNode>(node), guest::At<game::MovieTrack>(track),
                            guest::At<game::MovieTrackKey>(from),
                            guest::At<game::MovieTrackKey>(to), t);
  };
  if (g_added == nullptr || guest::LoadU8(base, kTrackPropertiesReady) == 0) {
    apply();
    return;
  }
  uint32_t property = guest::LoadU32(base, track);
  uint32_t descriptor = kTrackProperties + 12 * property;
  bool adds = property < kTrackPropertyCount && guest::LoadU8(base, descriptor + 8) == 0;
  uint32_t type = property < kTrackPropertyCount ? guest::LoadU32(base, descriptor + 4) : 3;
  if (type >= 3) {
    apply();
    return;
  }
  uint32_t target = TrackTarget(base, node, track, descriptor);
  if (RenderOnly() || subtick::UiSamples_Sampling()) {
    if (adds && !g_put_back_targets.contains(target)) {
      return;  // an add the update wouldn't undo: once a tick
    }
    g_render_only_writes.push_back({target, guest::LoadU32(base, target)});
    apply();
    return;
  }
  if (adds) {
    g_added->push_back({target, guest::LoadU32(base, target)});
  }
  apply();
}

extern "C" GUEST_FUNC(sub_82585C40) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_ApplyUiMovieTrack(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                           ctx.f1.f64);
}

// A UI movie on a render-only pass, from its state before the logic pass's
// update, with running animations moved on by the frame's part of a step
// (kUiMovieStep, in 60ths of a second). Clamped as the update clamps a queued
// one; a looping one isn't wrapped early.
namespace {
constexpr float kUiMovieStep = 2.0f;  // UiMovie::Update's step (0x820021A8)

void MoveOn(game::AnimationSlot* slot, float amount) {
  if (slot->hold != 0) {
    return;
  }
  float time = slot->time;
  time = slot->backwards != 0 ? time - amount : time + amount;
  const float length = slot->animation->length;
  slot->time = time < 0.0f ? 0.0f : time > length ? length : time;
}

void MoveOnBy(game::UiMovie* movie, float amount) {
  for (int32_t i = 0; i < movie->queue.count; i++) {
    game::AnimationSlot* slot = movie->queue.ItemAtPosition(uint32_t(i));
    MoveOn(slot, amount);
    if (slot->with_next == 0) {
      break;  // the update steps no further
    }
  }
  for (int32_t i = 0; i < movie->looping.count; i++) {
    MoveOn(movie->looping.ItemAtPosition(uint32_t(i)), amount);
  }
}

void BlendUiMovie(uint8_t* base, uint32_t movie_address) {
  MoveOnBy(guest::At<game::UiMovie>(movie_address),
           kUiMovieStep * subtick::GetFramePacer().FrameProgress());
}

// In the menus: the drawing the last logic pass's messages did, in order, to
// draw again on render-only passes.
struct MenuDrawCall {
  enum Kind { kUiMovie, kGarageStage, kParkingArea, kPowerGraph };
  Kind kind;
  uint32_t r3, r4, r5;
  float f1 = 0.0f, f2 = 0.0f;  // kPowerGraph: the graph's left x and its base y
  size_t curve = 0;            // kPowerGraph: its car data's curve in g_power_curves
};
std::vector<MenuDrawCall> g_menu_draw_calls;
uint64_t g_menu_draw_pass = ~0ull;
bool g_menu_redrawing = false;  // during PerFrameLogic_RedrawMenuUiMovies

void NoteMenuDrawCall(MenuDrawCall call) {
  const uint64_t pass = subtick::GameMessages_PassNumber();
  if (pass != g_menu_draw_pass) {
    g_menu_draw_pass = pass;
    g_menu_draw_calls.clear();
  }
  g_menu_draw_calls.push_back(call);
}

void RedrawParkingArea(guest::Guest& g, uint32_t area);
void RedrawPowerGraph(guest::Guest& g, const MenuDrawCall& call);

bool NotingMenuDrawCalls() {
  return SBX_GET(subtick) && !RenderOnly() &&
         subtick::GameMessages_Delivering() && !subtick::GameMessages_InRace();
}
}  // namespace

void subtick::PerFrameLogic_RedrawMenuUiMovies(guest::Guest& g) {
  if (g_menu_draw_pass != subtick::GameMessages_LastLogicPass()) {
    return;  // the logic pass's messages drew nothing
  }
  g_menu_redrawing = true;
  for (const MenuDrawCall& call : g_menu_draw_calls) {
    // Through the wrappers below.
    if (call.kind == MenuDrawCall::kUiMovie) {
      // Skip a movie the logic pass let go of (UiMovie +16 live and +20 saved
      // scenes gone): leaving network mode hit RestorePose on a null scene.
      if (call.r3 == 0 || guest::LoadU32(g.base, call.r3 + 16) == 0 ||
          guest::LoadU32(g.base, call.r3 + 20) == 0) {
        continue;
      }
      PerFrameLogic_UpdateUiMovie(g, call.r3, call.r4);
    } else if (call.kind == MenuDrawCall::kGarageStage) {
      PerFrameLogic_GarageStageStep(g, call.r3, call.r4, call.r5);
    } else if (call.kind == MenuDrawCall::kPowerGraph) {
      RedrawPowerGraph(g, call);
    } else {
      RedrawParkingArea(g, call.r3);
    }
  }
  g_menu_redrawing = false;
}

// AudioManager::PlayCue (sub_821196D0; from vtable 0x82008318's 2D and 3D
// cue slots, sub_82119808 and sub_821197D8). No sounds while redrawing the
// menus (the logic pass already started them: the garage car's doors) or
// while tick replay samples a UI movie.
uint32_t subtick::PerFrameLogic_PlayCue(guest::Guest& g, uint32_t manager, uint32_t slot,
                                        uint32_t cue, uint32_t position, uint32_t volume,
                                        uint32_t is_3d) {
  [[maybe_unused]] uint8_t* base = g.base;
  if (g_menu_redrawing || subtick::UiSamples_Sampling()) {
    return 0;
  }
  game::AudioManagerPlayCue(g, guest::At<game::AudioManager>(manager),
                            guest::At<guest::i32_be>(slot), guest::At<guest::i32_be>(cue), position,
                            guest::At<uint8_t>(is_3d));
  return g.ctx.r3.u32;  // what the native leaves in r3 (no caller reads it)
}

extern "C" GUEST_FUNC(sub_821196D0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = subtick::PerFrameLogic_PlayCue(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                              ctx.r7.u32, ctx.r8.u32);
}

// Tick replay's UI samples (subtick/ui_samples.h): after a movie's update on
// a tick, the movie drawn without advancing from its animations before the
// update moved on by half a tick and a whole tick, as a render-only pass
// would draw it, then put back as the update left it. Track writes are put
// back and sounds dropped as on render-only passes.
namespace {
struct AnimationLists {
  std::array<uint8_t, sizeof(game::AnimationList)> queue{}, looping{};
};

AnimationLists CopyAnimationLists(const game::UiMovie* movie) {
  AnimationLists lists;
  std::memcpy(lists.queue.data(), &movie->queue, lists.queue.size());
  std::memcpy(lists.looping.data(), &movie->looping, lists.looping.size());
  return lists;
}

void SetAnimationLists(game::UiMovie* movie, const AnimationLists& lists) {
  std::memcpy(&movie->queue, lists.queue.data(), lists.queue.size());
  std::memcpy(&movie->looping, lists.looping.data(), lists.looping.size());
}

void SampleUiMovie(guest::Guest& g, uint32_t movie_address, const AnimationLists& before) {
  uint8_t* base = g.base;
  game::UiMovie* movie = guest::At<game::UiMovie>(movie_address);
  const AnimationLists after = CopyAnimationLists(movie);
  std::vector<AddedTarget> added;
  for (int sample = 0; sample < 2; sample++) {
    if (!subtick::UiSamples_BeginSample(sample)) {
      break;
    }
    SetAnimationLists(movie, before);
    MoveOnBy(movie, kUiMovieStep * subtick::UiSamples_Progress());
    std::vector<AddedTarget>* added_before = g_added;
    g_added = &added;
    g_update_depth++;
    game::UiMovieUpdate(g, movie, true);  // draws only
    g_update_depth--;
    g_added = added_before;
    for (auto it = g_render_only_writes.rbegin(); it != g_render_only_writes.rend(); ++it) {
      guest::StoreU32(base, it->target, it->before);
    }
    g_render_only_writes.clear();
    SetAnimationLists(movie, after);
    subtick::UiSamples_EndSample();
  }
  subtick::UiSamples_FinishMovie();
}
}  // namespace

// UiMovie::Update (sub_8211D4B8): r3 = the movie, r4 = 0 advances a frame
// and draws, 1 only draws. Advancing is replayed on render-only passes (the
// race start countdown is a 240-frame movie). With tick replay, a tick's
// outermost advancing update is sampled for the frames between ticks.
uint32_t subtick::PerFrameLogic_UpdateUiMovie(guest::Guest& g, uint32_t movie, uint32_t draw_only) {
  [[maybe_unused]] uint8_t* base = g.base;
  bool tracks = SBX_GET(subtick);
  std::vector<AddedTarget>* added_before = g_added;
  if (tracks) {
    if (g_update_depth == g_added_by_depth.size()) {
      g_added_by_depth.emplace_back();
    }
    g_added = &g_added_by_depth[g_update_depth++];
    g_added->clear();
  }
  if (tracks && g_update_depth == 1 && NotingMenuDrawCalls()) {
    NoteMenuDrawCall({MenuDrawCall::kUiMovie, movie, draw_only, 0});
  }
  // In a race, a render-only pass draws only the UI movies the logic pass
  // drew, or the HUD shows for a frame after the result takes it down.
  const bool race = subtick::GameMessages_InRace();
  uint32_t running = movie;  // r3 as passed when the update is skipped
  auto update = [&] {
    running = game::UiMovieUpdate(g, guest::At<game::UiMovie>(movie), draw_only != 0);
  };
  bool sampled = false;
  AnimationLists before;
  if (!SBX_GET(subtick)) {
    update();
  } else if (draw_only != 0) {
    g_ui_movie_draws.SkipUnmatched(race);
    g_ui_movie_draws.Run(base, movie, update);
  } else {
    if (g_update_depth == 1 && !RenderOnly() && !subtick::UiSamples_Sampling() &&
        subtick::UiSamples_Wanted()) {
      sampled = true;
      before = CopyAnimationLists(guest::At<game::UiMovie>(movie));
      subtick::UiSamples_BeginMovie(movie);
    }
    g_ui_movies.SkipUnmatched(race);
    g_ui_movies.Run(base, movie, update, [&] { BlendUiMovie(base, movie); });
    if (sampled) {
      subtick::UiSamples_EndTickDraw();
    }
  }
  if (tracks) {
    if (!RenderOnly()) {
      NotePutBackTargets(base, *g_added);
    }
    g_update_depth--;
    if (g_update_depth == 0) {
      for (auto it = g_render_only_writes.rbegin(); it != g_render_only_writes.rend(); ++it) {
        guest::StoreU32(base, it->target, it->before);
      }
      g_render_only_writes.clear();
    }
  }
  g_added = added_before;
  if (sampled) {
    SampleUiMovie(g, movie, before);
  }
  return running;
}

extern "C" GUEST_FUNC(sub_8211D4B8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = subtick::PerFrameLogic_UpdateUiMovie(g, ctx.r3.u32, ctx.r4.u32);
}

// RaceHud::UpdateCountdown (sub_82210730): r3 the HUD. Runs the countdown movie
// (+612) and stores whether it's still going in +436, which the countdown
// state's Update (sub_8216AA40) waits on. Called from that state's Draw
// (sub_8216A1C8), so +436 keeps the logic pass's value on render-only passes:
// otherwise a replay after a race could stay in the countdown state.
void subtick::PerFrameLogic_UpdateCountdown(guest::Guest& g, uint32_t hud) {
  uint8_t* base = g.base;
  game::RaceHud* race_hud = guest::At<game::RaceHud>(hud);
  if (!SBX_GET(subtick) || !RenderOnly()) {
    game::RaceHudUpdateCountdown(g, race_hud);
    return;
  }
  constexpr uint32_t kCountingDown = 436;
  const uint32_t counting_down = guest::LoadU32(base, hud + kCountingDown);
  game::RaceHudUpdateCountdown(g, race_hud);
  guest::StoreU32(base, hud + kCountingDown, counting_down);
}

extern "C" GUEST_FUNC(sub_82210730) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_UpdateCountdown(g, ctx.r3.u32);
}

// GarageStage::Step: `turn` nonzero turns the car a step (sub_8217DD48): r3 the stage's holder (+0 the stage),
// r5 whether to clamp the camera's pitch. Called from the menus' messages
// once a tick; redrawn on render-only passes from the logic pass's
// before-state, with its camera and car blended.
namespace {
constexpr uint32_t kGarageStageBytes = 6208;
ReplayFromLogicPass g_garage_stage(kGarageStageBytes, true);

bool GarageStageBlended() {
  return SBX_GET(subtick) &&
         !subtick::GameMessages_InRace();
}
}  // namespace

void subtick::PerFrameLogic_GarageStageStep(guest::Guest& g, uint32_t holder, uint32_t option,
                                            uint32_t turn) {
  [[maybe_unused]] uint8_t* base = g.base;
  const uint32_t stage = guest::LoadU32(base, holder);
  if (!GarageStageBlended() || stage == 0) {
    subtick::CarTransforms_MenuSceneBegin();
    game::GarageStageStep(g, guest::At<game::GarageStageHolder>(holder), turn != 0);
    subtick::CarTransforms_MenuSceneEnd();
    return;
  }
  if (g_update_depth == 0 && NotingMenuDrawCalls()) {
    NoteMenuDrawCall({MenuDrawCall::kGarageStage, holder, option, turn});
  }
  subtick::CarTransforms_MenuStageBegin();
  subtick::CarTransforms_MenuSceneBegin();
  subtick::TickTags_OwnerBegin(subtick::kOwnerStage);
  g_garage_stage.Run(base, stage, [&] {
    game::GarageStageStep(g, guest::At<game::GarageStageHolder>(holder), turn != 0);
  });
  subtick::TickTags_OwnerEnd();
  subtick::CarTransforms_MenuSceneEnd();
  subtick::CarTransforms_MenuStageEnd();
}

extern "C" GUEST_FUNC(sub_8217DD48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_GarageStageStep(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The parking area's scene (sub_82225DE0, r3 the area, [0x8280DE60]): sets
// its camera (+592 eye, +608 target, set once a tick) and draws its scenery.
// Its handler (sub_8222C840, message 0) then draws the cars: draw object
// +5004 set, sub_82225918, sub_820C93A8, sub_820C5BA0 (draw object, 0).
// Redrawn on render-only passes with the camera blended; nothing in it steps.
namespace {
constexpr uint32_t kDrawObject = 0x826B2B24;  // holds the draw object
constexpr uint32_t kDrawObjectCarsShown = 5004;

void RedrawParkingArea(guest::Guest& g, uint32_t area) {
  subtick::PerFrameLogic_DrawCourseView(g, area);  // the wrapper below
  const uint32_t draw = guest::LoadU32(g.base, kDrawObject);
  if (draw == 0) {
    return;
  }
  guest::StoreU32(g.base, draw + kDrawObjectCarsShown, 1);
  game::LocationScreenUpdateView(g);              // sub_82225918
  debug::FrameStateDiff_UpdateCarScene(g);        // sub_820C93A8
  debug::FrameStateDiff_DrawCarScene(g, draw, 0);  // sub_820C5BA0
}
}  // namespace

void subtick::PerFrameLogic_DrawCourseView(guest::Guest& g, uint32_t screen) {
  game::LocationScreen* screen_object = guest::At<game::LocationScreen>(screen);
  if (!GarageStageBlended()) {
    subtick::CarTransforms_MenuSceneBegin();
    game::DrawCourseView(g, screen_object);
    subtick::CarTransforms_MenuSceneEnd();
    return;
  }
  if (g_update_depth == 0 && NotingMenuDrawCalls()) {
    NoteMenuDrawCall({MenuDrawCall::kParkingArea, screen, 0, 0});
  }
  subtick::CarTransforms_MenuStageBegin();
  subtick::CarTransforms_MenuSceneBegin();
  subtick::TickTags_OwnerBegin(subtick::kOwnerStage);
  game::DrawCourseView(g, screen_object);
  subtick::TickTags_OwnerEnd();
  subtick::CarTransforms_MenuSceneEnd();
  subtick::CarTransforms_MenuStageEnd();
}

extern "C" GUEST_FUNC(sub_82225DE0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawCourseView(g, ctx.r3.u32);
}

// PowerGraph::Draw (sub_8217A620): f1 left x, f2 base y, r6 a CarData (often
// on the caller's stack). Draws 2 x 31 segments (Line::RecordFlat,
// sub_82179558) from +1280 rev limit, +1292 32 torque points 400 rpm apart,
// +1420 scale. r3 is passed on. Callers (sub_821DD790, sub_8224E050,
// sub_8224E0E0) draw it once a tick, so it's redrawn on render-only passes
// from a copy of the curve: the car data may be gone by then.
namespace {
constexpr uint32_t kCurveStart = 1280;
constexpr uint32_t kCurveEnd = 1424;    // past +1420
std::vector<std::array<uint8_t, kCurveEnd - kCurveStart>> g_power_curves;
uint64_t g_power_curves_pass = ~0ull;

void RedrawPowerGraph(guest::Guest& g, const MenuDrawCall& call) {
  if (call.curve >= g_power_curves.size()) {
    return;
  }
  uint8_t* base = g.base;
  guest::StackFrame frame(g.ctx, (kCurveEnd + 15) & ~15u);
  const uint32_t car = frame.Local(0);
  std::memcpy(base + car + kCurveStart, g_power_curves[call.curve].data(),
              kCurveEnd - kCurveStart);
  game::PowerGraphDraw(g, call.f1, call.f2, guest::At<game::CarData>(car));
}
}  // namespace

void subtick::PerFrameLogic_DrawPowerGraph(guest::Guest& g, uint32_t stage, double x, double y,
                                           uint32_t car_data) {
  [[maybe_unused]] uint8_t* base = g.base;
  if (g_update_depth == 0 && NotingMenuDrawCalls()) {
    const uint64_t pass = subtick::GameMessages_PassNumber();
    if (pass != g_power_curves_pass) {
      g_power_curves_pass = pass;
      g_power_curves.clear();
    }
    MenuDrawCall call{MenuDrawCall::kPowerGraph, stage, 0, 0};
    call.f1 = float(x);
    call.f2 = float(y);
    call.curve = g_power_curves.size();
    auto& curve = g_power_curves.emplace_back();
    std::memcpy(curve.data(), base + car_data + kCurveStart, curve.size());
    NoteMenuDrawCall(call);
  }
  game::PowerGraphDraw(g, x, y, guest::At<game::CarData>(car_data));
}

extern "C" GUEST_FUNC(sub_8217A620) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawPowerGraph(g, ctx.r3.u32, ctx.f1.f64, ctx.f2.f64, ctx.r6.u32);
}

// Scrolling text (the garage's ticker): a record per text, found by id in the
// movie's node map (movie+39884, sub_8211B4E0): +4 set, +8 frame count,
// +12 frames to wait, +16 speed. TickerText::Offset (sub_8211B9D0, r3 the
// movie, r4 the text's draw: +0 x, +8 width, +120 id) returns the x from the
// frame count; TickerText::Step (sub_8211BB10, r3 movie, r4 id) counts a
// frame, from the queued text draw (sub_8211CF58). On render-only passes the
// step is skipped and the x blended from the last two counts, not across a
// wrap (a jump over kTickerJump); tick replay's UI samples blend it the same
// way at their own time.
namespace {
constexpr uint32_t kMovieNodeMap = 39884;
constexpr uint32_t kTickerTextId = 120;
constexpr uint32_t kTickerFrames = 8;
constexpr float kTickerJump = 64.0f;

uint32_t TickerRecord(uint8_t* base, uint32_t movie, uint32_t id) {
  const uint32_t slot =
      game::FindTextSlot(guest::At<game::MovieTextMap>(movie + kMovieNodeMap), int32_t(id));
  return slot ? guest::LoadU32(base, slot) : 0;
}
}  // namespace

void subtick::PerFrameLogic_TickerStep(guest::Guest& g, uint32_t movie, uint32_t text_id) {
  if (SBX_GET(subtick) && RenderOnly()) {
    return;
  }
  game::TickerTextStep(guest::At<game::UiMovie>(movie), int32_t(text_id));
}

extern "C" GUEST_FUNC(sub_8211BB10) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_TickerStep(g, ctx.r3.u32, ctx.r4.u32);
}

double subtick::PerFrameLogic_TickerOffset(guest::Guest& g, uint32_t movie, uint32_t draw) {
  uint8_t* base = g.base;
  auto offset = [&] {
    return double(game::TickerTextOffset(g, guest::At<game::UiMovie>(movie),
                                         guest::At<game::UiMovieTextDraw>(draw)));
  };
  const bool sampling = subtick::UiSamples_Sampling();
  if (!SBX_GET(subtick) || !(RenderOnly() || sampling)) {
    return offset();
  }
  const uint32_t record = TickerRecord(base, movie, guest::LoadU32(base, draw + kTickerTextId));
  if (record == 0) {
    return offset();
  }
  const uint32_t frames = guest::LoadU32(base, record + kTickerFrames);
  const double now = offset();
  if (frames == 0) {
    return now;
  }
  // The x one frame count earlier: what the logic pass drew.
  guest::StoreU32(base, record + kTickerFrames, frames - 1);
  const double before = offset();
  guest::StoreU32(base, record + kTickerFrames, frames);
  const float progress =
      sampling ? subtick::UiSamples_Progress() : subtick::GetFramePacer().FrameProgress();
  const float t = std::clamp(progress, 0.0f, 1.0f);
  return std::fabs(now - before) > kTickerJump ? now : before + (now - before) * t;
}

extern "C" GUEST_FUNC(sub_8211B9D0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.f1.f64 = subtick::PerFrameLogic_TickerOffset(g, ctx.r3.u32, ctx.r4.u32);
}

// ModelAnimations::Apply (sub_8257A460, r3 the model; from Scenery::Draw, every
// pass): two lists, +304 (16-byte entries, time +12) and +364 (32-byte
// entries, time +16); each: +0 set, +4 count's address, +8 clips (80 bytes:
// start +72, end +76), +16 entries. Each time steps one frame a call. On a
// render-only pass each is applied at the logic pass's time plus the frame's
// progress (held at the clip's end), then the times are put back. A model the
// logic pass didn't step, or that changed since, is applied as it is.
namespace {
struct AnimationListLayout {
  uint32_t offset, entry_bytes, time;
};
constexpr AnimationListLayout kModelAnimationLists[] = {{304, 16, 12}, {364, 32, 16}};
constexpr uint32_t kAnimationListSet = 0;
constexpr uint32_t kAnimationListCount = 4;
constexpr uint32_t kAnimationListClips = 8;
constexpr uint32_t kAnimationListEntries = 16;
constexpr uint32_t kAnimationClipBytes = 80;
constexpr uint32_t kAnimationClipEnd = 76;

void ModelAnimationTimes(uint8_t* base, uint32_t model, std::vector<uint32_t>& times,
                         std::vector<float>& ends) {
  times.clear();
  ends.clear();
  for (const AnimationListLayout& layout : kModelAnimationLists) {
    const uint32_t list = model + layout.offset;
    if (guest::LoadU32(base, list + kAnimationListSet) == 0) {
      continue;
    }
    const uint32_t count = guest::LoadU32(base, guest::LoadU32(base, list + kAnimationListCount));
    const uint32_t entries = guest::LoadU32(base, list + kAnimationListEntries);
    const uint32_t clips = guest::LoadU32(base, list + kAnimationListClips);
    for (uint32_t i = 0; i < count && i < 4096; i++) {
      times.push_back(entries + i * layout.entry_bytes + layout.time);
      ends.push_back(guest::LoadFloat(base, clips + i * kAnimationClipBytes + kAnimationClipEnd));
    }
  }
}

struct ModelAnimationTicks {
  uint64_t tick = ~0ull;
  std::vector<float> before, after;
};
std::unordered_map<uint32_t, ModelAnimationTicks> g_model_animations;
std::vector<uint32_t> g_animation_times;
std::vector<float> g_animation_ends;

std::vector<float> ReadTimes(uint8_t* base, const std::vector<uint32_t>& times) {
  std::vector<float> values(times.size());
  for (size_t i = 0; i < times.size(); i++) {
    values[i] = guest::LoadFloat(base, times[i]);
  }
  return values;
}

void WriteTimes(uint8_t* base, const std::vector<uint32_t>& times, const std::vector<float>& values) {
  for (size_t i = 0; i < times.size(); i++) {
    guest::StoreFloat(base, times[i], values[i]);
  }
}
}  // namespace

void subtick::PerFrameLogic_AnimateModel(guest::Guest& g, uint32_t model) {
  uint8_t* base = g.base;
  game::Model* model_object = guest::At<game::Model>(model);
  if (!SBX_GET(subtick)) {
    game::AnimateModel(g, model_object);
    return;
  }
  const uint64_t tick = subtick::GetFramePacer().TicksReleased();
  ModelAnimationTimes(base, model, g_animation_times, g_animation_ends);
  std::vector<float> now = ReadTimes(base, g_animation_times);
  if (!RenderOnly()) {
    ModelAnimationTicks& ticks = g_model_animations[model];
    ticks.before = now;
    game::AnimateModel(g, model_object);
    ticks.after = ReadTimes(base, g_animation_times);
    ticks.tick = tick;
    return;
  }
  auto it = g_model_animations.find(model);
  if (it != g_model_animations.end() && it->second.tick == tick && it->second.after == now) {
    const float t = std::clamp(subtick::GetFramePacer().FrameProgress(), 0.0f, 1.0f);
    std::vector<float> at = it->second.before;
    for (size_t i = 0; i < at.size(); i++) {
      at[i] = std::min(at[i] + t, std::max(at[i], g_animation_ends[i]));
    }
    WriteTimes(base, g_animation_times, at);
  }
  game::AnimateModel(g, model_object);
  WriteTimes(base, g_animation_times, now);
}

extern "C" GUEST_FUNC(sub_8257A460) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_AnimateModel(g, ctx.r3.u32);
}

// The car's draw flag (Car::DrawUpdate's r3 + 4296; 0 draws nothing). Set
// once a tick by Car::TickUpdate (sub_8215A788); the cockpit view's second
// draw a pass sees 0. Replays don't set it again per view, so the cockpit
// flickered: on render-only passes each call gets the flag the logic pass's
// same call (by car and order) had.
// Hidden on purpose, fixed at its default. To bring it back, restore these
// lines and SBX_GET it where its constant is used.
// SBX_SETTING_BOOL(per_tick_car_draw_flag, true, "Game", "Fixes: Interpolation",
//                  "On render-only passes, give each car draw the draw flag the logic pass's "
//                  "same call had (the cockpit flickered in replays)");
constexpr bool kPerTickCarDrawFlag = true;

namespace {
constexpr uint32_t kDrawFlagOffset = 4296;  // from Car::DrawUpdate's r3

class HoldDrawFlag {
 public:
  void Apply(uint8_t* base, uint32_t object) {
    uint64_t pass = subtick::GameMessages_PassNumber();
    if (pass != pass_) {
      pass_ = pass;
      occurrences_.clear();
    }
    size_t occurrence = size_t(occurrences_[object]++);
    uint32_t address = object + kDrawFlagOffset;
    if (!RenderOnly()) {
      std::vector<uint32_t>& values = logic_[object];
      if (occurrence == 0) {
        values.clear();
      }
      values.push_back(guest::LoadU32(base, address));
      return;
    }
    auto it = logic_.find(object);
    if (it == logic_.end() || occurrence >= it->second.size()) {
      return;  // no such call on the logic pass
    }
    guest::StoreU32(base, address, it->second[occurrence]);
  }

 private:
  uint64_t pass_ = ~0ull;
  std::unordered_map<uint32_t, int> occurrences_;
  std::unordered_map<uint32_t, std::vector<uint32_t>> logic_;
};
HoldDrawFlag g_draw_flag;
}  // namespace

// --log_cockpit_draw: one line per Car::DrawUpdate call: draw and interior
// flags (+4296, +4300), hide flag (+5028), parts word (+5084), draw mode
// (+32), view mode ([[0x826B29C8]] + 1860), active camera passes (+588) and
// the type (+584) of passes 0 and 3.
SBX_SETTING_BOOL(log_cockpit_draw, false, "Logging", "Debugging",
                 "The next 300 car draws' flags and camera passes.");

namespace {
constexpr uint32_t kViewports = 0x826B29C8;  // [..] + 0: viewport 0
uint32_t g_cockpit_log_lines = 0;

bool GuestPointer(uint32_t address) {
  return address >= 0x40000000 && address < 0x90000000;
}

void LogCockpitDraw(uint8_t* base, uint32_t object) {
  if (!SBX_GET(log_cockpit_draw) || g_cockpit_log_lines >= 300) {
    return;
  }
  uint32_t viewport = guest::LoadU32(base, kViewports);
  int64_t view = GuestPointer(viewport) ? int64_t(guest::LoadU32(base, viewport + 1860)) : -1;
  uint32_t active = 0;
  for (uint32_t i = 0; i < 21; i++) {
    if (guest::LoadU32(base, kCameraPasses + i * 592 + 588) != 0) {
      active |= 1u << i;
    }
  }
  SBX_LOG_INFO("cockpit draw (pass {} {}): object {:08X} draw {} interior {} hidden {} parts {:08X} "
               "mode {} view {} active passes {:06X} type0 {} type3 {}",
               subtick::GameMessages_PassNumber(), RenderOnly() ? "render" : "logic", object,
               guest::LoadU32(base, object + 4296), guest::LoadU32(base, object + 4300),
               guest::LoadU32(base, object + 5028), guest::LoadU32(base, object + 5084),
               guest::LoadU32(base, object + 32), view, active,
               guest::LoadU32(base, kCameraPasses + 584),
               guest::LoadU32(base, kCameraPasses + 3 * 592 + 584));
  g_cockpit_log_lines++;
}
}  // namespace

// Car::DrawUpdate (sub_820DA930, r3 = the car - 4288), every pass: lowers
// the boost (car+704, set each tick) by 1.0, then poses and draws the car.
// The boost is replayed on render-only passes so the turbo gauge doesn't fall.
void subtick::PerFrameLogic_CarDrawUpdate(guest::Guest& g, uint32_t car) {
  [[maybe_unused]] uint8_t* base = g.base;
  const uint32_t object = car;
  if (SBX_GET(subtick) && kPerTickCarDrawFlag) {
    g_draw_flag.Apply(base, object);
  }
  LogCockpitDraw(base, object);
  subtick::CarTransforms_Record(base, object + kDrawUpdateCarOffset);
  subtick::TickTags_OwnerBegin(object + kDrawUpdateCarOffset);  // its draws' owner
  subtick::CarTransformRestore pose =
      subtick::CarTransforms_DrawBegin(base, object + kDrawUpdateCarOffset);
  auto draw_update = [&] { game::SceneModelDrawUpdate(g, guest::At<game::SceneModel>(car)); };
  if (!SBX_GET(subtick)) {
    draw_update();
  } else {
    g_boost.Run(base, object + kDrawUpdateBoostOffset, draw_update);
  }
  subtick::CarTransforms_DrawEnd(base, pose);
  subtick::TickTags_OwnerEnd();
}

extern "C" GUEST_FUNC(sub_820DA930) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_CarDrawUpdate(g, ctx.r3.u32);
}

// RaceOverlays::Run (sub_8215BE00, r3 = a list of 25; from Update handler
// sub_8215C0A0): updates each (vtable slot 4), then records it (slot 5): the
// opponent marker, tire smoke, light trails, world-space sprites recorded
// with a camera pass's +144. While paused, handler sub_8215C0A8 only records
// (sub_8215BE80). With --subtick the recording moves to just before
// Race::DrawStep on every pass, once pass 0 holds the blended camera, or the
// sprites shake against the world.
namespace {
// --log_race_overlays: a line is logged, with 4 before and 4 after, when its
// pattern (numbers taken out) differs from the last of its pass and line kind.
int g_overlay_log_lines = 2000;
std::deque<std::string> g_overlay_log_before;  // latest lines not logged
std::map<std::string, std::string> g_overlay_log_patterns;
int g_overlay_log_after = 0;

std::string OverlayLogPattern(const std::string& line) {
  std::string pattern;
  for (char c : line) {
    if (c < '0' || c > '9') {
      pattern += c;
    } else if (pattern.empty() || pattern.back() != '#') {
      pattern += '#';
    }
  }
  return pattern;
}

template <typename... Args>
void LogOverlays(std::format_string<Args...> format, Args&&... args) {
  if (!SBX_GET(log_race_overlays) || g_overlay_log_lines <= 0) {
    return;
  }
  const char* pass_kind = RenderOnly() ? "render-only" : "logic";
  std::string message = std::format(format, std::forward<Args>(args)...);
  std::string line = std::format("race overlays: pass {} ({}), tick {}: {}",
                                 subtick::GameMessages_PassNumber(), pass_kind,
                                 subtick::GetFramePacer().TicksReleased(), message);
  const std::string kind = std::string(pass_kind) + " " + message.substr(0, message.find(' '));
  std::string& last = g_overlay_log_patterns[kind];
  std::string pattern = OverlayLogPattern(message);
  if (pattern != last) {
    last = pattern;
    for (const std::string& before : g_overlay_log_before) {
      SBX_LOG_INFO("{}", before);
      g_overlay_log_lines--;
    }
    g_overlay_log_before.clear();
    g_overlay_log_after = 5;  // this line and the 4 after
  }
  if (g_overlay_log_after > 0) {
    g_overlay_log_after--;
    SBX_LOG_INFO("{}", line);
    g_overlay_log_lines--;
    return;
  }
  g_overlay_log_before.push_back(std::move(line));
  if (g_overlay_log_before.size() > 4) {
    g_overlay_log_before.pop_front();
  }
}

void SaveOverlays(uint8_t* base, uint32_t list, bool paused) {
  g_overlay_list = list;
  g_overlay_paused = paused;
  g_overlay_tick = subtick::GetFramePacer().TicksReleased();
  uint8_t* cameras = base + kCameraPasses;
  g_overlay_cameras.assign(cameras, cameras + kCameraPassesBytes);
}
}  // namespace

void subtick::PerFrameLogic_RunRaceOverlays(guest::Guest& g, uint32_t list) {
  [[maybe_unused]] uint8_t* base = g.base;
  if (!SBX_GET(subtick)) {
    game::RaceOverlaysRun(g, guest::At<guest::ptr<game::CarOverlays>>(list));
    return;
  }
  if (RenderOnly()) {
    return;  // not expected: Update isn't delivered
  }
  SaveOverlays(base, list, false);
  LogOverlays("updated (RaceOverlays::Run), list {:08X}", list);
  // The original's frame (stwu r1,-112(r1)).
  guest::StackFrame frame(g.ctx, 112);
  ForEachOverlay(g, list, kOverlayUpdateSlot);
}

extern "C" GUEST_FUNC(sub_8215BE00) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_RunRaceOverlays(g, ctx.r3.u32);
}

// RaceOverlays::Record (sub_8215BE80, r3 = the list), from the paused Update
// handler sub_8215C0A8. Moved to before Race::DrawStep as for Run, or the
// overlays flicker while paused.
void subtick::PerFrameLogic_RecordRaceOverlays(guest::Guest& g, uint32_t list) {
  [[maybe_unused]] uint8_t* base = g.base;
  if (!SBX_GET(subtick) || !subtick::GameMessages_InRace() || RenderOnly()) {
    game::RaceOverlaysRecord(g, guest::At<guest::ptr<game::CarOverlays>>(list));
    return;
  }
  SaveOverlays(base, list, true);
  LogOverlays("recorded while paused (RaceOverlays::Record), list {:08X}", list);
}

extern "C" GUEST_FUNC(sub_8215BE80) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_RecordRaceOverlays(g, ctx.r3.u32);
}

namespace subtick {

void PerFrameLogic_RecordRaceOverlays(guest::Guest& g) {
  uint8_t* base = g.base;
  // Updated (or recorded while paused) on the latest tick. A logic pass's
  // draw step can come before its update, so the tick before counts too, but
  // only after an update: after the paused recording, resuming a free run
  // drew the destroyed health gauge again for a tick.
  uint64_t tick = GetFramePacer().TicksReleased();
  const bool latest = g_overlay_tick == tick;
  const bool before_update = !RenderOnly() && !g_overlay_paused && g_overlay_tick + 1 == tick;
  if (!SBX_GET(subtick) || g_overlay_list == 0 || !(latest || before_update)) {
    LogOverlays("draw step: not recorded (last updated on tick {})", g_overlay_tick);
    return;
  }
  LogOverlays("draw step: recorded (updated on tick {})", g_overlay_tick);
  // The other camera passes as the overlays' update saw them (Draw reuses
  // them for other views), except those holding this frame's blend (pass 0,
  // the mirror), which would judder against the blended cars.
  uint8_t* cameras = base + kCameraPasses;
  std::vector<uint32_t> swapped;
  std::vector<uint8_t> current;   // to put back
  if (g_overlay_cameras.size() == kCameraPassesBytes) {
    for (uint32_t offset = kCameraPassBytes; offset < kCameraPassesBytes; offset += kCameraPassBytes) {
      if (CarTransforms_HoldsFrameCamera(base, kCameraPasses + offset)) {
        continue;
      }
      swapped.push_back(offset);
      current.insert(current.end(), cameras + offset, cameras + offset + kCameraPassBytes);
      std::memcpy(cameras + offset, g_overlay_cameras.data() + offset, kCameraPassBytes);
    }
  }
  {
    guest::StackFrame frame(g.ctx, 112);
    ForEachOverlay(g, g_overlay_list, kOverlayRecordSlot);
  }
  for (size_t i = 0; i < swapped.size(); i++) {
    std::memcpy(cameras + swapped[i], current.data() + i * kCameraPassBytes, kCameraPassBytes);
  }
}

}  // namespace subtick

// World-space sprites: four corners (x, y, z, pad; 16 floats at +80) written
// once a tick, recorded through the camera pass's view-projection (r4 + 144).
// With the camera blended, tick-value corners ran ahead of their car. Each
// recorder blends them between their last two ticks, then puts them back. A
// corner that moved more than kMaxSpriteStep in a tick is a new sprite.
namespace {
constexpr uint32_t kSpriteCountOffset = 0x109F0;
constexpr uint32_t kSpriteCornersOffset = 80;
constexpr uint32_t kSpriteStride = 64;
constexpr uint32_t kMaxSprites = 500;
constexpr float kMaxSpriteStep = 10.0f;

bool BlendSprites() {
  return SBX_GET(subtick) && subtick::GameMessages_InRace();
}

float SpriteProgress() {
  return std::clamp(subtick::GetFramePacer().FrameProgress(), 0.0f, 1.0f);
}

// Sprite lists, matched by list and order in the pass (each overlay fills
// and records the shared list in turn).
struct SpriteList {
  std::vector<float> before, now;
};
std::map<std::pair<uint32_t, int>, SpriteList> g_sprite_lists;
uint64_t g_sprite_pass = ~0ull;
std::map<uint32_t, int> g_sprite_occurrences;

// Single sprites, matched by sprite and order in the pass.
struct SingleSprite {
  std::array<float, 16> before{}, now{};
  int ticks = 0;
};
std::map<std::pair<uint32_t, int>, SingleSprite> g_single_sprites;
uint64_t g_single_sprite_pass = ~0ull;
std::map<uint32_t, int> g_single_sprite_occurrences;

// The opponent marker's center, blended in sub_8212BDA0; its corners aren't
// blended again.
struct MarkerCentre {
  std::array<float, 3> before{}, now{};
  int ticks = 0;
  uint64_t pass = ~0ull;
};
std::unordered_map<uint32_t, MarkerCentre> g_marker_centres;
bool g_in_marker_record = false;
// Tick replay: the marker being recorded on a logic pass, its center as
// blended and its last two ticks'.
struct MarkerNote {
  bool active = false;
  std::array<float, 3> at{}, before{}, now{};
};
MarkerNote g_marker_note;
}  // namespace

// Sprite list recorder (sub_821281B0, r3 = the list, r4 = the camera pass):
// the light trails.
uint32_t subtick::PerFrameLogic_RecordSpriteList(guest::Guest& g, uint32_t list,
                                                 uint32_t camera_pass, uint32_t layer) {
  [[maybe_unused]] uint8_t* base = g.base;
  const game::CameraPass* pass_at = guest::At<game::CameraPass>(camera_pass);
  if (!BlendSprites()) {
    return game::RecordSpriteList(g, list, pass_at, layer);
  }
  uint32_t count = std::min(guest::LoadU32(base, list + kSpriteCountOffset), kMaxSprites);
  auto corner = [&](uint32_t i, uint32_t k) {
    return list + kSpriteCornersOffset + kSpriteStride * i + 4 * k;
  };
  uint64_t pass = subtick::GameMessages_PassNumber();
  if (pass != g_sprite_pass) {
    g_sprite_pass = pass;
    g_sprite_occurrences.clear();
  }
  SpriteList& sprites = g_sprite_lists[{list, g_sprite_occurrences[list]++}];
  if (!RenderOnly()) {
    sprites.before = std::move(sprites.now);
    sprites.now.resize(count * 16);
    for (uint32_t i = 0; i < count; i++) {
      for (uint32_t k = 0; k < 16; k++) {
        sprites.now[i * 16 + k] = guest::LoadFloat(base, corner(i, k));
      }
    }
  }
  float t = SpriteProgress();
  std::vector<std::pair<uint32_t, float>> saved;
  uint32_t paired = std::min<uint32_t>(
      count, uint32_t(std::min(sprites.before.size(), sprites.now.size()) / 16));
  for (uint32_t i = 0; i < paired; i++) {
    const float* a = &sprites.before[i * 16];
    const float* b = &sprites.now[i * 16];
    bool same = true, near = true;
    for (uint32_t k = 0; k < 16; k++) {
      same = same && guest::LoadFloat(base, corner(i, k)) == b[k];
      near = near && std::isfinite(a[k]) && std::abs(b[k] - a[k]) <= kMaxSpriteStep;
    }
    if (!same || !near) {
      continue;
    }
    float recorded[16];
    for (uint32_t k = 0; k < 16; k++) {
      recorded[k] = b[k];
      if (k % 4 == 3) {
        continue;
      }
      recorded[k] = a[k] + (b[k] - a[k]) * t;
      saved.push_back({corner(i, k), b[k]});
      guest::StoreFloat(base, corner(i, k), recorded[k]);
    }
    if (!RenderOnly()) {
      subtick::TickNotes_AddSprite(recorded, a, b);  // tick replay moves it on between ticks
    }
  }
  const uint32_t result = game::RecordSpriteList(g, list, pass_at, layer);
  for (const auto& [address, value] : saved) {
    guest::StoreFloat(base, address, value);
  }
  return result;
}

extern "C" GUEST_FUNC(sub_821281B0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = subtick::PerFrameLogic_RecordSpriteList(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Single sprite recorder (sub_82127C08, r3 = the sprite, r4 = the camera
// pass): the opponent marker.
uint32_t subtick::PerFrameLogic_RecordSprite(guest::Guest& g, uint32_t sprite, uint32_t camera_pass,
                                             uint32_t layer) {
  [[maybe_unused]] uint8_t* base = g.base;
  const game::CameraPass* pass_at = guest::At<game::CameraPass>(camera_pass);
  if (!BlendSprites() || g_in_marker_record) {
    if (g_in_marker_record && g_marker_note.active) {
      // The opponent marker, built around its blended center: tick replay
      // moves its corners with the center.
      float recorded[16];
      for (uint32_t k = 0; k < 16; k++) {
        recorded[k] = guest::LoadFloat(base, sprite + kSpriteCornersOffset + 4 * k);
      }
      subtick::TickNotes_AddCentred(recorded, g_marker_note.at.data(), g_marker_note.before.data(),
                                    g_marker_note.now.data());
    }
    return game::RecordSprite(g, sprite, pass_at, layer);
  }
  uint64_t pass = subtick::GameMessages_PassNumber();
  if (pass != g_single_sprite_pass) {
    g_single_sprite_pass = pass;
    g_single_sprite_occurrences.clear();
  }
  int occurrence = g_single_sprite_occurrences[sprite]++;
  std::array<float, 16> corners;
  for (uint32_t k = 0; k < 16; k++) {
    corners[k] = guest::LoadFloat(base, sprite + kSpriteCornersOffset + 4 * k);
  }
  SingleSprite& state = g_single_sprites[{sprite, occurrence}];
  if (!RenderOnly()) {
    state.before = state.now;
    state.now = corners;
    state.ticks++;
  }
  bool blend = state.ticks >= 2 && corners == state.now;
  for (uint32_t k = 0; blend && k < 16; k++) {
    blend = std::isfinite(state.before[k]) &&
            std::abs(state.now[k] - state.before[k]) <= kMaxSpriteStep;
  }
  if (!blend) {
    return game::RecordSprite(g, sprite, pass_at, layer);
  }
  float t = SpriteProgress();
  float recorded[16];
  for (uint32_t k = 0; k < 16; k++) {
    recorded[k] = corners[k];
    if (k % 4 != 3) {
      recorded[k] = state.before[k] + (state.now[k] - state.before[k]) * t;
      guest::StoreFloat(base, sprite + kSpriteCornersOffset + 4 * k, recorded[k]);
    }
  }
  if (!RenderOnly()) {
    subtick::TickNotes_AddSprite(recorded, state.before.data(), state.now.data());
  }
  const uint32_t result = game::RecordSprite(g, sprite, pass_at, layer);
  for (uint32_t k = 0; k < 16; k++) {
    guest::StoreFloat(base, sprite + kSpriteCornersOffset + 4 * k, corners[k]);
  }
  return result;
}

extern "C" GUEST_FUNC(sub_82127C08) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = subtick::PerFrameLogic_RecordSprite(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The opponent marker's record (sub_8212BDA0, vtable slot 5; r3 = the overlay,
// r4 = the camera pass index). Builds the sprite on the stack from its center
// (+176, set once a tick) and axes facing the camera's eye (+400). The axes
// change every frame with the blended camera, so the corners never match the
// tick's: the center is blended here instead, then put back.
extern "C" GUEST_FUNC(sub_8212BDA0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::Marker* marker = guest::At<game::Marker>(ctx.r3.u32);
  const uint32_t pass_index = ctx.r4.u32;
  if (!BlendSprites()) {
    game::MarkerRecord(g, marker, pass_index);
    return;
  }
  constexpr uint32_t kCentreOffset = 176;
  uint32_t overlay = ctx.r3.u32;
  uint32_t address = overlay + kCentreOffset;
  std::array<float, 3> center;
  for (uint32_t k = 0; k < 3; k++) {
    center[k] = guest::LoadFloat(base, address + 4 * k);
  }
  MarkerCentre& state = g_marker_centres[overlay];
  uint64_t pass = subtick::GameMessages_PassNumber();
  if (!RenderOnly() && state.pass != pass) {
    // Once a logic pass (unchanged while paused).
    state.pass = pass;
    state.before = state.now;
    state.now = center;
    state.ticks++;
  }
  bool blend = state.ticks >= 2 && center == state.now;
  for (uint32_t k = 0; blend && k < 3; k++) {
    blend = std::isfinite(state.before[k]) &&
            std::abs(state.now[k] - state.before[k]) <= kMaxSpriteStep;
  }
  if (blend) {
    float t = SpriteProgress();
    for (uint32_t k = 0; k < 3; k++) {
      guest::StoreFloat(base, address + 4 * k,
                        state.before[k] + (state.now[k] - state.before[k]) * t);
    }
  }
  g_marker_note.active = blend && !RenderOnly();
  if (g_marker_note.active) {
    const float t = SpriteProgress();
    for (uint32_t k = 0; k < 3; k++) {
      g_marker_note.at[k] = state.before[k] + (state.now[k] - state.before[k]) * t;
    }
    g_marker_note.before = state.before;
    g_marker_note.now = state.now;
  }
  g_in_marker_record = true;
  game::MarkerRecord(g, marker, pass_index);
  g_in_marker_record = false;
  g_marker_note.active = false;
  if (blend) {
    for (uint32_t k = 0; k < 3; k++) {
      guest::StoreFloat(base, address + 4 * k, center[k]);
    }
  }
}

// RaceCamera::Update (sub_821573E0, via Update handler 0x82157948). In the
// rival intro cutscene it steps the scripted camera and, inside sub_82153A10,
// draws the rival's logo with RivalLogo::Draw (sub_8220F7B0, r3 = the logo's
// movie entry). With kRedrawRivalLogo, render-only passes deliver Update to
// this handler alone: only the logo is drawn, with the logic pass's entry, or
// it flickers. It goes through sub_8211E378 to UiMovie::Update, whose replay
// keeps it advancing once a tick.
namespace {
bool g_in_rival_cutscene = false;
uint32_t g_rival_logo = 0;  // the last logic pass's entry, or 0
}  // namespace

void subtick::PerFrameLogic_DrawRivalLogo(guest::Guest& g, uint32_t logo) {
  if (g_in_rival_cutscene) {
    g_rival_logo = logo;
  }
  game::RivalLogoDraw(g, guest::At<game::RivalLogo>(logo));
}

extern "C" GUEST_FUNC(sub_8220F7B0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawRivalLogo(g, ctx.r3.u32);
}

void subtick::PerFrameLogic_UpdateRaceCamera(guest::Guest& g, uint32_t camera, uint32_t argument) {
  [[maybe_unused]] uint8_t* base = g.base;
  if (!RenderOnly()) {
    g_rival_logo = 0;
    g_in_rival_cutscene = true;
    game::RaceCameraUpdate(g, guest::At<game::RaceModeMember>(camera),
                           guest::At<game::MessageDispatcher>(argument));
    g_in_rival_cutscene = false;
    return;
  }
  if (g_rival_logo == 0) {
    return;
  }
  // The original's stack frame (stwu r1,-208(r1)).
  guest::StackFrame frame(g.ctx, 208);
  PerFrameLogic_DrawRivalLogo(g, g_rival_logo);
}

extern "C" GUEST_FUNC(sub_821573E0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_UpdateRaceCamera(g, ctx.r3.u32, ctx.r4.u32);
}

// The cockpit dials: sub_820E3EB0 (speedometer, tachometer) and sub_820E4178
// (the other needles), r3 = the dash, r4 = the car. Stateless: each pass maps
// the gauges (car +696 speed, +700 revs, +704 boost, +712, +716, +720) to
// needle angles. The angle map (sub_820D32D0, tachometer sub_820D3388) jumps
// at its range's ends: inside it, ((value - from) / (to - from)) * (end -
// start) without the start added back. A tiny difference at the end of the
// range swung the needle end to end, so render-only passes read the logic
// pass's same call's values (by dash, car and order), put back after.
// Hidden on purpose, fixed at its default. To bring it back, restore these
// lines and SBX_GET it where its constant is used.
// SBX_SETTING_BOOL(per_tick_cockpit_dials, true, "Game", "Fixes: Interpolation",
//                  "Pose the cockpit dials' needles from the logic pass's gauge values on "
//                  "render-only passes (above 30 fps they flipped between their ends)");
constexpr bool kPerTickCockpitDials = true;

namespace {
constexpr std::array<uint32_t, 6> kDialGaugeOffsets = {696, 700, 704, 712, 716, 720};
using DialGauges = std::array<uint32_t, 6>;

DialGauges ReadDialGauges(uint8_t* base, uint32_t car) {
  DialGauges gauges;
  for (size_t i = 0; i < gauges.size(); i++) {
    gauges[i] = guest::LoadU32(base, car + kDialGaugeOffsets[i]);
  }
  return gauges;
}

void WriteDialGauges(uint8_t* base, uint32_t car, const DialGauges& gauges) {
  for (size_t i = 0; i < gauges.size(); i++) {
    guest::StoreU32(base, car + kDialGaugeOffsets[i], gauges[i]);
  }
}

class HoldDialGauges {
 public:
  template <typename Call>
  void Run(uint8_t* base, uint32_t dash, uint32_t car, Call&& call) {
    uint64_t pass = subtick::GameMessages_PassNumber();
    if (pass != pass_) {
      pass_ = pass;
      occurrences_.clear();
    }
    uint64_t key = (uint64_t(dash) << 32) | car;
    size_t occurrence = size_t(occurrences_[key]++);
    DialGauges now = ReadDialGauges(base, car);
    if (!RenderOnly()) {
      std::vector<DialGauges>& calls = held_[key];
      if (occurrence == 0) {
        calls.clear();
      }
      calls.push_back(now);
      call();
      return;
    }
    auto it = held_.find(key);
    if (it == held_.end() || it->second.empty()) {
      call();
      return;
    }
    const std::vector<DialGauges>& calls = it->second;
    WriteDialGauges(base, car, calls[std::min(occurrence, calls.size() - 1)]);
    call();
    WriteDialGauges(base, car, now);
  }

 private:
  uint64_t pass_ = ~0ull;
  std::unordered_map<uint64_t, int> occurrences_;
  std::unordered_map<uint64_t, std::vector<DialGauges>> held_;
};
HoldDialGauges g_dial_gauges;

bool HoldDials() {
  return SBX_GET(subtick) && kPerTickCockpitDials;
}
}  // namespace

void subtick::PerFrameLogic_DrawDialNeedles(guest::Guest& g, uint32_t dials, uint32_t block,
                                            uint32_t pass) {
  [[maybe_unused]] uint8_t* base = g.base;
  auto draw = [&] {
    game::InteriorDialsDrawNeedles(g, guest::At<game::InteriorDials>(dials),
                                   guest::At<game::SceneModelBlock>(block),
                                   guest::At<game::CameraPass>(pass));
  };
  if (!HoldDials()) {
    draw();
    return;
  }
  g_dial_gauges.Run(base, dials, block, draw);
}

extern "C" GUEST_FUNC(sub_820E3EB0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawDialNeedles(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

void subtick::PerFrameLogic_DrawMeterNeedles(guest::Guest& g, uint32_t meters, uint32_t block,
                                             uint32_t pass) {
  [[maybe_unused]] uint8_t* base = g.base;
  auto draw = [&] {
    game::InteriorMetersDrawNeedles(g, guest::At<game::InteriorMeters>(meters),
                                    guest::At<game::SceneModelBlock>(block),
                                    guest::At<game::CameraPass>(pass));
  };
  if (!HoldDials()) {
    draw();
    return;
  }
  g_dial_gauges.Run(base, meters, block, draw);
}

extern "C" GUEST_FUNC(sub_820E4178) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::PerFrameLogic_DrawMeterNeedles(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
