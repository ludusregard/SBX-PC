// Race loading (--native_race_loading): the course set-up state machine,
// loading screen movies, UiMovie::SetFrames and the pending system request.

#include "base/settings.h"
#include "game/race_states.h"
#include "game/game_modes.h"
#include "game/mode_tick.h"
#include "game/race_camera.h"
#include "game/race_setup.h"

SBX_SETTING_BOOL(native_race_loading, true, "Overrides", "Race", "Race loading.");

namespace {

using game::MessageDispatcher;
using game::ScreenFades;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

struct CourseSetup {
  game::StateTable machine;
  u32_be unknown_9608;
  uint8_t unknown_9612[4];
  u32_be unknown_9616[2];
  uint8_t unknown_9624[4];
  u32_be unknown_9628[3];
  u32_be loading_course;  // Cleared once the course is ready.
  u32_be end_ticks;
  u32_be fading;          // 1 once WaitDraw has started the fade out.
};
GUEST_OFFSET(CourseSetup, loading_course, 9640);
GUEST_OFFSET(CourseSetup, fading, 9648);

constexpr uint32_t kMessageStarted = 2;
constexpr uint32_t kMessageCourseReady = 3;
constexpr uint32_t kMessageDrawn = 4;
constexpr uint32_t kMessageDone = 50;
constexpr uint32_t kStateWaitCourse = 3;

// [0x82001BE4], [0x82001BE8]
constexpr int32_t kFadeInPasses = 5;
constexpr int32_t kFadeOutPasses = 15;
constexpr int32_t kOpaque = 255;

constexpr uint32_t kScenery = 0x826B51F4;    // Pointer.
constexpr uint32_t kTrackMesh = 0x826B57FC;  // Collision mesh block, +8 its state.
constexpr uint32_t kRoute = 0x826B57F0;      // Route block, +8 its state.
constexpr uint32_t kText = 0x826C7F98;       // Pointer.
constexpr uint32_t kCarScene = 0x826B2B24;   // Pointer.
constexpr uint32_t kLoaded = 2;

// Debug print texts; the print itself is compiled out.
constexpr uint32_t kWaitingCourseText = 0x82009204;
constexpr uint32_t kWaitingDrawText = 0x82009218;

constexpr uint32_t kLoadingScreen = 0x8280EE6C;  // The screen shown.
constexpr uint32_t kLoadingMovies = 0x8280EE70;
constexpr uint32_t kLoadingAnimations = 0x826278F0;
constexpr int32_t kLoadingScreens = 3;
// Probably a sign-in or device change.
constexpr uint32_t kSystemRequest = 0x8280FE38;

constexpr uint32_t kChunkEnd = 0x54524D00;      // "TRM"
constexpr uint32_t kChunkText = 0x54585400;     // "TXT"
constexpr uint32_t kChunkPrimary = 0x50524D00;  // "PRM"
constexpr uint32_t kChunkPicture = 0x50494300;  // "PIC"

struct MovieChunk {
  u32_be tag;
  u32_be size;  // To the next chunk.
  uint8_t unknown_8[64];
  u32_be frames;
};
GUEST_OFFSET(MovieChunk, frames, 72);

struct UiMovieData {
  uint8_t unknown_0[16];
  u32_be chunks;  // The live scene's first chunk.
};

bool On() { return SBX_GET(native_race_loading); }

// CourseSetup handlers.
constexpr uint32_t kStart = 0x8214FA98;          // CourseSetup::Start
constexpr uint32_t kBegin = 0x8214F460;          // CourseSetup::Begin
constexpr uint32_t kWaitCourse = 0x8214FB30;     // CourseSetup::WaitCourse
constexpr uint32_t kOnCourseReady = 0x8214F450;  // CourseSetup::OnCourseReady
constexpr uint32_t kWaitDraw = 0x8214FC30;       // CourseSetup::WaitDraw
constexpr uint32_t kRestart = 0x8214FD28;        // CourseSetup::Restart
constexpr uint32_t kEndTick = 0x8214FD80;        // CourseSetup::EndTick
constexpr uint32_t kNothing = 0x821611F0;        // Empty function.

// States: 1 started, 3 waiting for the course, 4 waiting for the draw,
// 7 done, 32 restarted, 37 ending, 35 ended.
constexpr game::Transition kCourseSetupRules[] = {
    {1, 0, kStart, 0},      {1, 2, kBegin, 3},          {3, 0, kWaitCourse, 0},
    {3, 3, kOnCourseReady, 4}, {4, 0, kWaitDraw, 0},     {4, 4, 0, 7},
    {7, 44, 0, 32},         {32, 0, kRestart, 0},       {7, 49, 0, 37},
    {37, 0, kEndTick, 0},   {37, 50, kNothing, 35},
};

uint32_t Word(uint32_t address) { return *At<u32_be>(address); }

void Post(MessageDispatcher& dispatcher, uint32_t id) {
  dispatcher.queued += 1;
  const uint32_t slot = (dispatcher.read + dispatcher.queued - 1) % MessageDispatcher::kQueue;
  game::Message& message = dispatcher.queue[slot];
  message.id = id;
  message.arguments[0] = 0;
  message.arguments[1] = 0;
}

void DebugPrint(Guest& g, uint32_t text) {
  g.Call(sub_821611F0, 500u, 100u, 0u, text);  // Compiled out.
}

ScreenFades& Fades() { return *At<ScreenFades>(game::kScreenFades); }

// CourseSetup::Start: returns the passes, as the fade leaves r3.
int32_t Start(MessageDispatcher& dispatcher) {
  Post(dispatcher, kMessageStarted);
  game::ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
  return kFadeInPasses;
}

// CourseSetup::WaitCourse
void WaitCourse(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  const bool ready = g.Call(sub_820F1DF8, Word(kScenery)) != 0 &&  // Scenery::IsLoaded
                     Word(kTrackMesh + 8) == kLoaded && Word(kRoute + 8) == kLoaded &&
                     g.Call(sub_8220FA18, Word(kText)) != 0 &&  // Text::IsLoaded
                     g.Call(sub_821172C0) == 0;                 // DataTables::IsLoading
  if (!ready) {
    DebugPrint(g, kWaitingCourseText);
    return;
  }
  Post(dispatcher, kMessageCourseReady);
  setup.fading = 0;
}

// CourseSetup::WaitDraw
void WaitDraw(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  if (setup.fading == 0) {
    if (g.Call(sub_8209D8D0) == 0) {  // Archive::QueueLength
      if (Fades().alpha[0] != kOpaque) {
        game::ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
      }
      setup.fading = 1;
    }
  } else if (Fades().alpha[0] == kOpaque) {
    Post(dispatcher, kMessageDrawn);
    setup.unknown_9608 = 0;
    setup.fading = 0;
    return;
  }
  DebugPrint(g, kWaitingDrawText);
}

// CourseSetup::Restart
void Restart(CourseSetup& setup, MessageDispatcher& dispatcher) {
  setup.machine.state = kStateWaitCourse;
  Post(dispatcher, kMessageCourseReady);
}

// CourseSetup::EndTick
void EndTick(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  setup.end_ticks = setup.end_ticks + 1;
  const bool done = g.Call(sub_820F1DF8, Word(kScenery)) != 0 &&            // Scenery::IsLoaded
                    int32_t(g.Call(sub_820C5550, Word(kCarScene))) == 1 &&  // CarScene::LoadsDone
                    g.Call(sub_8209D8D0) == 0 &&                            // Archive::QueueLength
                    setup.end_ticks > 2 && (Fades().out_count[0] | Fades().in_count[0]) == 0;
  if (done) {
    Post(dispatcher, kMessageDone);
  } else {
    g.Call(sub_820C93A8);  // CarScene::Update
  }
}

int32_t LoadingScreenIndex(int32_t screen) {
  return screen == -1 ? int32_t(*At<i32_be>(kLoadingScreen)) : screen;
}

// LoadingScreen::Run
void LoadingScreenRun(Guest& g, int32_t screen) {
  if (screen >= kLoadingScreens) {
    return;
  }
  const int32_t index = LoadingScreenIndex(screen);
  g.Call(sub_8211E378, *guest::Element<u32_be>(kLoadingMovies, index), 0u);  // UiMovie::Run
}

// LoadingScreen::Finish
void LoadingScreenFinish(Guest& g, int32_t screen) {
  if (screen >= kLoadingScreens) {
    return;
  }
  const int32_t index = LoadingScreenIndex(screen);
  g.Call(sub_8211E0E0, *guest::Element<u32_be>(kLoadingMovies, index),
         *guest::Element<u32_be>(kLoadingAnimations, index));  // UiMovie::FinishNamed
}

// UiMovie::SetFrames
void SetFrames(UiMovieData& movie, uint32_t frames, uint32_t text_frames) {
  for (MovieChunk* chunk = At<MovieChunk>(movie.chunks); chunk->tag != kChunkEnd;
       chunk = At<MovieChunk>(guest::AddressOf(chunk) + chunk->size)) {
    if (chunk->tag == kChunkText) {
      chunk->frames = text_frames;
    } else if (chunk->tag == kChunkPrimary || chunk->tag == kChunkPicture) {
      chunk->frames = frames;
    }
  }
}

// --- System request ---

// Writable state. The kinds' meanings are unknown.
constexpr uint32_t kRequestValue = 0x826B7418;
constexpr uint32_t kRequestLowest = 0x826B7404;
constexpr uint32_t kRequestHighest = 0x82608ADC;
constexpr uint32_t kRequestPad = 0x826AA884;       // Bit number into both masks.
constexpr uint32_t kRequestMaskA = 0x826B7414;
constexpr uint32_t kRequestMaskB = 0x826B741C;
constexpr uint32_t kRequestKind = 0x826B6574;      // 0 or 4109 to 4113.
constexpr uint32_t kRequestExtraLine = 0x826B7338;  // Adds a third debug line.
// Debug print texts (compiled out), from the Xbox Live test screen.
constexpr uint32_t kOutOfRangeText = 0x8201212C;
constexpr uint32_t kRequestTextA = 0x82012120;
constexpr uint32_t kRequestTextB = 0x820120F8;
constexpr uint32_t kRequestTextC = 0x820120EC;
constexpr uint32_t kKind4113Text = 0x82011E5C;

void Print(Guest& g, uint32_t x, uint32_t y, uint32_t color, uint32_t text) {
  g.Call(sub_821611F0, x, y, color, text);  // Compiled out.
}

// SystemRequest::Check: the per-kind steps stay recompiled.
bool CheckSystemRequest(Guest& g, uint32_t request) {
  const uint32_t value = Word(kRequestValue);
  if (value < Word(kRequestLowest) || value > Word(kRequestHighest)) {
    Print(g, 500, 250, 2, kOutOfRangeText);
    return false;
  }
  const uint32_t shift = Word(kRequestPad) & 63;
  const uint32_t bit = shift < 32 ? 1u << shift : 0;
  if ((bit & Word(kRequestMaskA)) == 0 || (bit & Word(kRequestMaskB)) == 0) {
    return false;
  }
  switch (int32_t(Word(kRequestKind))) {
    case 0:
      g.Call(sub_8228FCD8, request);
      break;
    case 4109:
      g.Call(sub_82290638, request);
      break;
    case 4110:
      g.Call(sub_8228FD88, request);
      break;
    case 4111:
      g.Call(sub_82290360, request);
      break;
    case 4112:
      if (int32_t(g.Call(sub_8228EF00, request)) < 0) {
        return false;
      }
      break;
    case 4113:
      g.Call(sub_8228EB10, request);
      break;
    default:
      break;
  }
  return true;
}

// SystemRequest::Answer: the per-kind answers stay recompiled.
void AnswerRequest(Guest& g, uint32_t request) {
  Print(g, 100, 30, 0, kRequestTextA);
  Print(g, 100, 630, 0, kRequestTextB);
  if (Word(kRequestExtraLine) != 0) {
    Print(g, 600, 400, 1, kRequestTextC);
  }
  switch (int32_t(Word(kRequestKind))) {
    case 0:
      g.Call(sub_8228EA80, request);
      break;
    case 4109:
      g.Call(sub_8228EFF8, request);
      break;
    case 4110:
      g.Call(sub_8228F0D8, request);
      break;
    case 4111:
      g.Call(sub_8228F2D0, request);
      break;
    case 4112:
      g.Call(sub_8228F3D0, request);
      break;
    case 4113:
      Print(g, 500, 100, 0, kKind4113Text);
      break;
    default:
      break;
  }
}

bool AnswerSystemRequest(Guest& g) {
  if (Word(kSystemRequest) == 0 || !CheckSystemRequest(g, Word(kSystemRequest))) {
    return false;
  }
  AnswerRequest(g, Word(kSystemRequest));
  return true;
}

// --- Race mode steps ---

// Idle states RaceMode::Reset sets (probably).
constexpr uint32_t kMachineIdle = 37;
constexpr uint32_t kOverlaysIdle = 6;
constexpr uint32_t kMachine128648Idle = 24;
constexpr uint32_t kCourseWaiting = 7;  // CourseSetup state RaceMode::Leave needs.
constexpr uint32_t kCourseDone = 35;    // CourseSetup state: pick the next mode.

game::RaceData* Race() { return At<game::RaceData>(Word(game::kRaceDataPointer)); }
uint32_t Text() { return Word(kText); }

// RaceFlags (race_states.h).
constexpr uint32_t kTitleFlag = 0x8000;
constexpr uint32_t kSessionFlag = 0x10000;

// RaceMode::Reset (probably)
void ResetMode(Guest& g, game::RaceMode& mode) {
  for (game::StateTable* machine :
       {&mode.course_setup, &mode.race_flow.machine, &mode.member.machine, &mode.world.machine,
        &mode.states.machine, &mode.scene_machine.machine, &mode.machine_138268}) {
    machine->state = kMachineIdle;
  }
  mode.machine_128648.state = kMachine128648Idle;
  mode.initialized = 1;
  mode.overlays.machine.state = kOverlaysIdle;
  Race()->entries.unknown_381796 = 1;
  g.Call(sub_8220FA80, Text());
}

// RaceMode::Resume (probably)
void ResumeMode(Guest& g, game::RaceMode& mode) {
  Race()->camera_flags &= ~(kTitleFlag | kSessionFlag);
  g.Call(sub_8220FCA0, Text());
  mode.initialized = 1;
}

// RaceMode::Leave (probably): returns whether it left.
bool LeaveMode(Guest& g, game::RaceMode& mode, uint32_t kind) {
  game::RaceData* race = Race();
  const game::Stages& stages = race->stages;
  const uint32_t stage_type = stages.stages[uint32_t(stages.unknown_804)].unknown_0;
  const bool system_link = race->play_mode == game::RaceData::kPlaySystemLink && stage_type != 1;
  if (mode.course_setup.state != kCourseWaiting || g.Call(sub_8220FC18, Text()) == 0) {
    g.Call(sub_8220FA68, Text());
    return false;
  }
  mode.initialized = 0;
  if (kind < 4) {
    Race()->camera_flags |= kind < 2 ? kTitleFlag : kSessionFlag;
    if (system_link) {
      g.Call(sub_8225E218);
    }
  } else if (kind == 4) {
    g.Call(sub_8225E218);
    Race()->camera_flags |= kTitleFlag;
  } else if (kind < 7) {
    Race()->camera_flags |= kSessionFlag;
  }
  return true;
}

// RaceMode::NextMode: runs every tick.
void NextMode(Guest& g, game::RaceMode& mode, game::NextMode* next) {
  next->change = 0;
  next->mode = 0;
  const bool initialized = mode.initialized != 0;
  if (initialized) {
    game::QueueMessage(&mode.mode.messages, 0);
  }
  game::QueueMessage(&mode.mode.messages, 1);
  const uint32_t state = mode.course_setup.state;
  if (state == 3 || state == 4) {
    LoadingScreenRun(g, -1);
  }
  AnswerSystemRequest(g);
  g.Call(sub_82106478, &mode.mode.messages);  // GameMessages::Dispatch (wrapped)
  if (mode.course_setup.state == kCourseDone) {
    game::race_states::ModeAfterRace(g, next);
  }
}

// CourseSetup::Init
void InitCourseSetup(CourseSetup& setup) {
  setup.machine.state = 1;
  game::AddTransitions(&setup.machine, guest::AddressOf(&setup), kCourseSetupRules);
  setup.end_ticks = 0;
}

}  // namespace

#define SBX_RACE_LOADING_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// CourseSetup::OnCourseReady: r3 the set-up. Returns it.
extern "C" REX_FUNC(sub_8214F450) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F450)
  At<CourseSetup>(ctx.r3.u32)->loading_course = 0;
}

// CourseSetup::Begin: r3 the set-up. Returns it.
extern "C" REX_FUNC(sub_8214F460) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F460)
  CourseSetup* setup = At<CourseSetup>(ctx.r3.u32);
  setup->unknown_9616[0] = 0;
  setup->unknown_9616[1] = 0;
  setup->unknown_9608 = 0;
  for (u32_be& word : setup->unknown_9628) {
    word = 0;
  }
}

// CourseSetup steps: r3 the set-up, r4 the dispatcher.
extern "C" REX_FUNC(sub_8214FA98) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FA98)
  ctx.r3.s64 = Start(*At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8214FB30) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FB30)
  const uint32_t dispatcher = ctx.r4.u32;
  WaitCourse(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

extern "C" REX_FUNC(sub_8214FC30) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FC30)
  const uint32_t dispatcher = ctx.r4.u32;
  WaitDraw(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

extern "C" REX_FUNC(sub_8214FD28) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FD28)
  Restart(*At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8214FD80) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FD80)
  const uint32_t dispatcher = ctx.r4.u32;
  EndTick(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

// LoadingScreen::Run and Finish: r3 the screen (-1 the one shown).
extern "C" REX_FUNC(sub_82245438) {
  SBX_RACE_LOADING_FALLBACK(sub_82245438)
  LoadingScreenRun(g, ctx.r3.s32);
}

extern "C" REX_FUNC(sub_82245618) {
  SBX_RACE_LOADING_FALLBACK(sub_82245618)
  LoadingScreenFinish(g, ctx.r3.s32);
}

// UiMovie::SetFrames: r3 the movie, r4 the frames, r5 the text's.
extern "C" REX_FUNC(sub_8228DF18) {
  SBX_RACE_LOADING_FALLBACK(sub_8228DF18)
  SetFrames(*At<UiMovieData>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// RaceMode steps: r3 the mode's interface at +32. sub_8214F848 also takes r4 the kind.
game::RaceMode* ModeOfInterface(uint32_t address) {
  return At<game::RaceMode>(address - uint32_t(offsetof(game::Mode, member2_vtable)));
}

extern "C" REX_FUNC(sub_8214F980) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F980)
  ResetMode(g, *ModeOfInterface(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8214FA18) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FA18)
  ResumeMode(g, *ModeOfInterface(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8214F848) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F848)
  ctx.r3.u64 = LeaveMode(g, *ModeOfInterface(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// RaceMode::NextMode: r3 the answer, r4 the mode. Returns r3.
extern "C" REX_FUNC(sub_82150580) {
  SBX_RACE_LOADING_FALLBACK(sub_82150580)
  const uint32_t out = ctx.r3.u32;
  NextMode(g, *At<game::RaceMode>(ctx.r4.u32), At<game::NextMode>(out));
  ctx.r3.u64 = out;
}

// SystemRequest::Check: r3 the request. Returns 1 when it can be answered.
extern "C" REX_FUNC(sub_82290708) {
  SBX_RACE_LOADING_FALLBACK(sub_82290708)
  ctx.r3.u64 = CheckSystemRequest(g, ctx.r3.u32) ? 1 : 0;
}

// SystemRequest::Answer: r3 the request.
extern "C" REX_FUNC(sub_8228FBC8) {
  SBX_RACE_LOADING_FALLBACK(sub_8228FBC8)
  AnswerRequest(g, ctx.r3.u32);
}

// Answers a pending system request. Returns 1 when answered.
extern "C" REX_FUNC(sub_82290810) {
  SBX_RACE_LOADING_FALLBACK(sub_82290810)
  ctx.r3.u64 = AnswerSystemRequest(g) ? 1 : 0;
}

// CourseSetup::Init: r3 the set-up.
extern "C" REX_FUNC(sub_8214FE68) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FE68)
  InitCourseSetup(*At<CourseSetup>(ctx.r3.u32));
}
