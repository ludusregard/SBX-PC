// Race loading: the course set-up state machine,
// loading screen movies, UiMovie::SetFrames and the pending system request.

#include "debug/frame_state_diff.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/online_requests.h"
#include "game/race_screens.h"
#include "game/type12_screens.h"
#include "game/course_scenery.h"
#include "game/data_tables.h"
#include "game/race_states.h"
#include "game/game_modes.h"
#include "game/mode_tick.h"
#include "game/race_camera.h"
#include "game/front_end_movies.h"
#include "game/race_setup.h"
#include "game/save_interface.h"
#include "game/scene.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "subtick/game_messages.h"


namespace {
using game::LoadingScreenRun;
using game::LoadingScreenFinish;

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

using game::QueueMessage;

void DebugPrint(Guest& g, uint32_t text) {
  // Compiled out in the game.
}

ScreenFades& Fades() { return *At<ScreenFades>(game::kScreenFades); }

// CourseSetup::Start: returns the passes, as the fade leaves r3.
int32_t Start(MessageDispatcher& dispatcher) {
  QueueMessage(&dispatcher, kMessageStarted);
  game::ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
  return kFadeInPasses;
}

// CourseSetup::WaitCourse
void WaitCourse(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  const bool ready = (game::SceneryIsLoaded(g, At<game::SceneryManager>(Word(kScenery)))) != 0 &&  // Scenery::IsLoaded
                     Word(kTrackMesh + 8) == kLoaded && Word(kRoute + 8) == kLoaded &&
                     game::TextIsLoaded() &&
                     (game::TheDataTables()->loads_pending != 0) == 0;                 // DataTables::IsLoading
  if (!ready) {
    DebugPrint(g, kWaitingCourseText);
    return;
  }
  QueueMessage(&dispatcher, kMessageCourseReady);
  setup.fading = 0;
}

// CourseSetup::WaitDraw
void WaitDraw(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  if (setup.fading == 0) {
    if (game::ArchiveQueueLength(g) == 0) {  // Archive::QueueLength
      if (Fades().alpha[0] != kOpaque) {
        game::ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
      }
      setup.fading = 1;
    }
  } else if (Fades().alpha[0] == kOpaque) {
    QueueMessage(&dispatcher, kMessageDrawn);
    setup.unknown_9608 = 0;
    setup.fading = 0;
    return;
  }
  DebugPrint(g, kWaitingDrawText);
}

// CourseSetup::Restart
void Restart(CourseSetup& setup, MessageDispatcher& dispatcher) {
  setup.machine.state = kStateWaitCourse;
  QueueMessage(&dispatcher, kMessageCourseReady);
}

// CourseSetup::EndTick
void EndTick(Guest& g, CourseSetup& setup, MessageDispatcher& dispatcher) {
  setup.end_ticks = setup.end_ticks + 1;
  const bool done = (game::SceneryIsLoaded(g, At<game::SceneryManager>(Word(kScenery)))) !=
                        0 &&  // Scenery::IsLoaded
                    game::CarSceneLoadsDone(g, *At<game::CarScene>(Word(kCarScene))) &&
                    game::ArchiveQueueLength(g) == 0 &&  // Archive::QueueLength
                    setup.end_ticks > 2 && (Fades().out_count[0] | Fades().in_count[0]) == 0;
  if (done) {
    QueueMessage(&dispatcher, kMessageDone);
  } else {
    debug::FrameStateDiff_UpdateCarScene(g);
  }
}

int32_t LoadingScreenIndex(int32_t screen) {
  return screen == -1 ? int32_t(*At<i32_be>(kLoadingScreen)) : screen;
}



// UiMovie::SetFrames: the live scene's nodes' drawing layers.
void SetFrames(game::UiMovie& movie, uint32_t frames, uint32_t text_frames) {
  for (game::MovieNode* node = At<game::MovieNode>(movie.live.address); node->tag != kChunkEnd;
       node = At<game::MovieNode>(guest::AddressOf(node) + node->size)) {
    if (node->tag == kChunkText) {
      node->layer = int32_t(text_frames);
    } else if (node->tag == kChunkPrimary || node->tag == kChunkPicture) {
      node->layer = int32_t(frames);
    }
  }
}

// Set once LoadingScreen::Show has run.
constexpr uint32_t kLoadingShown = 0x8280EE68;
// The loading screens' texts: "now loading" (child 3) on screens 0 and 2,
// and screen 0's tip, a pair of strings (children 9 and 10) of 14.
constexpr uint32_t kNowLoadingText = 1201;
constexpr uint32_t kFirstTip = 601;
constexpr int32_t kTips = 14;

void SetNodeVisible(game::UiMovie* movie, int32_t child, bool visible) {
  game::UiMovieFindNode(movie, -1, child)->visible = visible ? 1 : 0;
}

}  // namespace

// LoadingScreen::Show (sub_82245470): screen 0 to 2's movie (the one shown
// from then on) back to its pose, its frames set (unless -1), its texts and
// nodes set by screen, its animation restarted and looped. Screen 0 shows a
// tip picked by the clock's milliseconds, or hides the tip.
void game::LoadingScreenShow(Guest& g, uint32_t show_tip, uint32_t screen, int32_t frames) {
  if (screen >= uint32_t(kLoadingScreens)) {
    return;
  }
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t movie_address = *guest::Element<u32_be>(kLoadingMovies, screen);
  game::UiMovie* movie = game::MovieAt(movie_address);
  i32_be& shown = *At<i32_be>(kLoadingScreen);
  shown = int32_t(screen);
  game::ResetPose(g, movie);
  if (frames != -1) {
    SetFrames(*movie, uint32_t(frames), uint32_t(frames));
  }
  if (shown != 1) {
    game::SetMovieText(g, movie, 3, kNowLoadingText);
  }
  if (shown == 0) {
    if (show_tip != 0) {
      game::LocalTime* time = At<game::LocalTime>(frame.Local(80));
      game::xapi::LocalTimeNow(g, time);  // Local time.
      const uint32_t tip = uint32_t(int32_t(time->millisecond) % kTips + int32_t(kFirstTip)) * 2;
      SetNodeVisible(movie, 9, true);
      SetNodeVisible(movie, 10, true);
      game::SetMovieText(g, movie, 9, tip);
      game::SetMovieText(g, movie, 10, tip + 1);
    } else {
      SetNodeVisible(movie, 9, false);
      SetNodeVisible(movie, 10, false);
    }
  } else if (shown == 2) {
    SetNodeVisible(movie, 6, false);
    SetNodeVisible(movie, 8, false);
    SetNodeVisible(movie, 7, false);
  }
  const auto animation = [&] {
    return int32_t(*guest::Element<u32_be>(kLoadingAnimations, uint32_t(int32_t(shown))));
  };
  game::UiMovieFinishNamed(g, movie, animation());
  game::UiMoviePlayNamed(g, movie, animation(), 0, 0, 0, 0);
  game::LoopLastStarted(g, movie);
  *At<u32_be>(kLoadingShown) = 1;
}

namespace {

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
  // Compiled out in the game.
}

// SystemRequest::Check: the request's range and the pad's bits, then the
// step for the net state (online_requests.cpp).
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
  game::OnlineMatch* match = At<game::OnlineMatch>(request);
  switch (int32_t(Word(kRequestKind))) {
    case 0:
      game::OnlineRequestCheckIdle(g, match);
      break;
    case 4109:
      game::OnlineRequestCheckRanking(g, match);
      break;
    case 4110:
      game::OnlineRequestCheckBoardRead(g, match);
      break;
    case 4111:
      game::OnlineRequestCheckSession(g, match);
      break;
    case 4112:
      if (game::OnlineRequestCheckReadBoard(g, match) < 0) {
        return false;
      }
      break;
    case 4113:
      game::OnlineRequestCheckLeft(g, match);
      break;
    default:
      break;
  }
  return true;
}

// SystemRequest::Answer: the board read's answer (4112); the other kinds'
// answers only print (compiled out).
void AnswerRequest(Guest& g, uint32_t request) {
  Print(g, 100, 30, 0, kRequestTextA);
  Print(g, 100, 630, 0, kRequestTextB);
  if (Word(kRequestExtraLine) != 0) {
    Print(g, 600, 400, 1, kRequestTextC);
  }
  switch (int32_t(Word(kRequestKind))) {
    case 4112:
      game::OnlineRequestAnswerReadBoard(g, At<game::OnlineMatch>(request));
      break;
    case 4113:
      Print(g, 500, 100, 0, kKind4113Text);
      break;
    default:
      break;
  }
}

}  // namespace

bool game::AnswerSystemRequest(Guest& g) {
  if (Word(kSystemRequest) == 0 || !CheckSystemRequest(g, Word(kSystemRequest))) {
    return false;
  }
  AnswerRequest(g, Word(kSystemRequest));
  return true;
}

namespace {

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
  game::RaceFreeOnlineMatch(g);
}

// RaceMode::Resume (probably)
void ResumeMode(Guest& g, game::RaceMode& mode) {
  Race()->camera_flags &= ~(kTitleFlag | kSessionFlag);
  game::SystemLinkResultsDone();
  mode.initialized = 1;
}

// RaceMode::Leave (probably): returns whether it left.
bool LeaveMode(Guest& g, game::RaceMode& mode, uint32_t kind) {
  game::RaceData* race = Race();
  const game::Stages& stages = race->stages;
  const uint32_t stage_type = stages.stages[uint32_t(stages.unknown_804)].unknown_0;
  const bool system_link = race->play_mode == game::RaceData::kPlaySystemLink && stage_type != 1;
  if (mode.course_setup.state != kCourseWaiting || game::SystemLinkResultsReady(g) == 0) {
    game::RaceDialogSetConfirmed();
    return false;
  }
  mode.initialized = 0;
  if (kind < 4) {
    Race()->camera_flags |= kind < 2 ? kTitleFlag : kSessionFlag;
    if (system_link) {
      game::SystemLinkEndSession(g);  // SystemLink::EndSession
    }
  } else if (kind == 4) {
    game::SystemLinkEndSession(g);  // SystemLink::EndSession
    Race()->camera_flags |= kTitleFlag;
  } else if (kind < 7) {
    Race()->camera_flags |= kSessionFlag;
  }
  return true;
}

// RaceMode::NextMode: runs every tick.
void NextMode(Guest& g, game::RaceMode& mode, game::NextMode* next) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so ModeAfterRace's frame sits as it did.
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
  game::AnswerSystemRequest(g);
  subtick::DispatchGameMessages(g, guest::AddressOf(&mode.mode.messages));  // GameMessages::Dispatch (wrapped)
  if (mode.course_setup.state == kCourseDone) {
    game::race_states::ModeAfterRace(g, next);
  }
}

// CourseSetup::Init
void InitCourseSetup(guest::Guest& g, CourseSetup& setup) {
  static constexpr game::FunctorSlots kSlots[] = {
      {228, 356}, {164, 452}, {292, 580}, {100, 516}, {132, 388}, {740, 420}, {772, 484},
      {196, 548}, {708, 612}, {260, 676}, {324, 644}};
  setup.machine.state = 1;
  game::AddTransitionsOnFrame(g, &setup.machine, guest::AddressOf(&setup), kCourseSetupRules, kSlots, 864);
  setup.end_ticks = 0;
}

}  // namespace

#define SBX_RACE_LOADING_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

namespace game {

// LoadingScreen::Finish
void LoadingScreenFinish(Guest& g, int32_t screen) {
  if (screen >= kLoadingScreens) {
    return;
  }
  const int32_t index = LoadingScreenIndex(screen);
  game::UiMovieFinishNamed(g, At<UiMovie>(*guest::Element<u32_be>(kLoadingMovies, index)), int32_t(*guest::Element<u32_be>(kLoadingAnimations, index)));  // UiMovie::FinishNamed
}

// LoadingScreen::Run
void LoadingScreenRun(Guest& g, int32_t screen) {
  if (screen >= kLoadingScreens) {
    return;
  }
  const int32_t index = LoadingScreenIndex(screen);
  UiMovieRun(g, At<UiMovie>(*guest::Element<u32_be>(kLoadingMovies, index)), 0u);
}

}  // namespace game

// CourseSetup::OnCourseReady: r3 the set-up. Returns it.
extern "C" GUEST_FUNC(sub_8214F450) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F450)
  At<CourseSetup>(ctx.r3.u32)->loading_course = 0;
}

// CourseSetup::Begin: r3 the set-up. Returns it.
extern "C" GUEST_FUNC(sub_8214F460) {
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
extern "C" GUEST_FUNC(sub_8214FA98) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FA98)
  ctx.r3.s64 = Start(*At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8214FB30) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FB30)
  const uint32_t dispatcher = ctx.r4.u32;
  WaitCourse(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

extern "C" GUEST_FUNC(sub_8214FC30) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FC30)
  const uint32_t dispatcher = ctx.r4.u32;
  WaitDraw(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

extern "C" GUEST_FUNC(sub_8214FD28) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FD28)
  Restart(*At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8214FD80) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FD80)
  const uint32_t dispatcher = ctx.r4.u32;
  EndTick(g, *At<CourseSetup>(ctx.r3.u32), *At<MessageDispatcher>(dispatcher));
}

// LoadingScreen::Run and Finish: r3 the screen (-1 the one shown).
extern "C" GUEST_FUNC(sub_82245438) {
  SBX_RACE_LOADING_FALLBACK(sub_82245438)
  LoadingScreenRun(g, ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_82245618) {
  SBX_RACE_LOADING_FALLBACK(sub_82245618)
  LoadingScreenFinish(g, ctx.r3.s32);
}

// LoadingScreen::Show: r3 show the tip (screen 0), r4 the screen, r5 the
// movie's frames or -1.
extern "C" GUEST_FUNC(sub_82245470) {
  SBX_RACE_LOADING_FALLBACK(sub_82245470)
  game::LoadingScreenShow(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32);
}

// UiMovie::SetFrames: r3 the movie, r4 the frames, r5 the text's.
void game::SetMovieFrames(uint32_t movie, uint32_t frames, uint32_t text_frames) {
  SetFrames(*At<UiMovie>(movie), frames, text_frames);
}
extern "C" GUEST_FUNC(sub_8228DF18) {
  SBX_RACE_LOADING_FALLBACK(sub_8228DF18)
  game::SetMovieFrames(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// RaceMode steps: r3 the mode's interface at +32. sub_8214F848 also takes r4 the kind.
game::RaceMode* ModeOfInterface(uint32_t address) {
  return At<game::RaceMode>(address - uint32_t(offsetof(game::Mode, member2_vtable)));
}

extern "C" GUEST_FUNC(sub_8214F980) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F980)
  ResetMode(g, *ModeOfInterface(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8214FA18) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FA18)
  ResumeMode(g, *ModeOfInterface(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8214F848) {
  SBX_RACE_LOADING_FALLBACK(sub_8214F848)
  ctx.r3.u64 = LeaveMode(g, *ModeOfInterface(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// RaceMode::NextMode: r3 the answer, r4 the mode. Returns r3.
extern "C" GUEST_FUNC(sub_82150580) {
  SBX_RACE_LOADING_FALLBACK(sub_82150580)
  const uint32_t out = ctx.r3.u32;
  NextMode(g, *At<game::RaceMode>(ctx.r4.u32), At<game::NextMode>(out));
  ctx.r3.u64 = out;
}

// SystemRequest::Check: r3 the request. Returns 1 when it can be answered.
extern "C" GUEST_FUNC(sub_82290708) {
  SBX_RACE_LOADING_FALLBACK(sub_82290708)
  ctx.r3.u64 = CheckSystemRequest(g, ctx.r3.u32) ? 1 : 0;
}

// SystemRequest::Answer: r3 the request.
extern "C" GUEST_FUNC(sub_8228FBC8) {
  SBX_RACE_LOADING_FALLBACK(sub_8228FBC8)
  AnswerRequest(g, ctx.r3.u32);
}

// Answers a pending system request. Returns 1 when answered.
extern "C" GUEST_FUNC(sub_82290810) {
  SBX_RACE_LOADING_FALLBACK(sub_82290810)
  ctx.r3.u64 = game::AnswerSystemRequest(g) ? 1 : 0;
}

// CourseSetup::Init: r3 the set-up.
void game::CourseSetupInit(Guest& g, StateTable* setup) {
  InitCourseSetup(g, *At<CourseSetup>(guest::AddressOf(setup)));
}
extern "C" GUEST_FUNC(sub_8214FE68) {
  SBX_RACE_LOADING_FALLBACK(sub_8214FE68)
  game::CourseSetupInit(g, At<game::StateTable>(ctx.r3.u32));
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_8224546C) {
  SBX_RACE_LOADING_FALLBACK(sub_8224546C)
  (void)g;
}
extern "C" GUEST_FUNC(sub_82245654) {
  SBX_RACE_LOADING_FALLBACK(sub_82245654)
  (void)g;
}
