// The results screens after a race (--native_race_screens): RaceResults (race
// kinds 1 and 2, UI movie 7) and SplitResults (kinds 4 and 6, UI movie 8). In
// a system link race (kind 6) SplitResults' draw sends the result to the other
// console before the screen shows.

#include "base/settings.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

constexpr uint32_t kRaceResults = 0x8280DE28;   // [it] the RaceResults.
constexpr uint32_t kSplitResults = 0x8280DE2C;  // [it] the SplitResults.
// System link: ticks since the result went out, then since it was answered.
constexpr uint32_t kLinkTicks = 0x8280DE30;
constexpr uint32_t kLinkAnswered = 0x8280DE34;  // 1 once the other console's result came.

// The link's other consoles: LinkPeers (race_screens.h).
constexpr uint32_t kLinkSide = 0x826B65D8;  // byte: this console's side (0 or 1), 255 none.
constexpr uint32_t kStandingStartWord = 0x826B65D0;
// The sign-in watch: its state and the reason it was raised.
constexpr uint32_t kSignInState = 0x826AA81C;
constexpr uint32_t kSignInReason = 0x826AA83C;
constexpr uint32_t kLinkLostReason = 6;

constexpr int32_t kResultsMovie = 7;
constexpr int32_t kSplitResultsMovie = 8;
constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kPressedSlot = 10;  // ActionMapper: pressed this tick.
constexpr uint32_t kResultMessage = 23;

// The screens' pages and transitions.
constexpr int32_t kWaitPage = 0;
constexpr int32_t kDonePage = 1;
constexpr int32_t kIntro = 0;
constexpr int32_t kShow = 1;
constexpr int32_t kClose = 2;

// The result message: the frame's bytes with these written over them.
struct ResultMessage {
  uint8_t unknown_0[2];
  uint8_t id;
  uint8_t outcome;
  uint8_t unknown_4;
  uint8_t value_high;  // The value's top byte, its middle two, its low byte.
  guest::u16_be value_middle;
  uint8_t value_low;
};
GUEST_OFFSET(ResultMessage, value_low, 8);

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
RaceResults* Results() { return At<RaceResults>(Global(kRaceResults)); }
SplitResults* Split() { return At<SplitResults>(Global(kSplitResults)); }
RaceData* Race() { return At<RaceData>(Global(kRaceDataPointer)); }

// UiMovies::Find: a missing movie is address 0's word, as the game reads it.
uint32_t FindMovieAddress(int32_t id) {
  return *At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), id));
}

void PlayNamed(Guest& g, uint32_t movie, int32_t named) {
  g.Call(sub_8211DC88, movie, named, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
}

void PlayLooped(Guest& g, uint32_t movie, int32_t named) {
  PlayNamed(g, movie, named);
  UiMovieMoveNamedAnimation(MovieAt(movie), named, true);  // UiMovie::LoopNamed
}

uint32_t Run(Guest& g, uint32_t movie) {
  return g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
}

// ScreenPages::Init, Go and Finish (race_screens.cpp).
void InitPages(Guest& g, ScreenPages* pages, int32_t page) { g.Call(sub_82209840, pages, page); }
void GoPage(Guest& g, ScreenPages* pages, int32_t page, int32_t next, int32_t after) {
  g.Call(sub_82209810, pages, page, next, after);
}
void FinishStep(Guest& g, ScreenPages* pages, uint32_t done) { g.Call(sub_822097D0, pages, done); }

// UiMovie::SetText on a child of the movie's scene 2, with up to three of the
// string's arguments (the game leaves other registers as they were; strings
// without arguments don't read them).
void SetText(Guest& g, uint32_t movie, uint32_t child, uint32_t string, uint32_t a = 0,
             uint32_t b = 0, uint32_t c = 0) {
  g.Call(sub_8211C3C8, movie, 2, child, string, a, b, c, 0u);
}

ActionMapperEntry* PlayerEntry(uint32_t player) {
  const uint32_t index = *guest::Element<u32_be>(kPlayerEntryIndex, player);
  return guest::Element<ActionMapperEntry>(kMapperEntries, index);
}

// Accept, then back, on a player's pad unless its entry is blocked.
bool AcceptOrBack(Guest& g, ActionMapperEntry* entry) {
  for (const uint32_t action : {uint32_t(kMenuAccept), uint32_t(kMenuCancel)}) {
    if (entry->disabled != 1 &&
        (g.CallVirtual(entry->mapper.get(), kPressedSlot, action) & 0xFF) != 0) {
      return true;
    }
  }
  return false;
}

// The current stage's type, copied into the caller's frame at `at` as the
// game does (Stages::Copy).
uint32_t CurrentStageType(Guest& g, uint32_t at) {
  Stage* stage = At<Stage>(at);
  StagesCopy(g, stage, &Race()->stages, -1);
  return stage->unknown_0;
}

// A system link race (kind 6) outside its first stage type: the result goes
// to the other console.
bool LinkBattle(uint32_t stage_type) {
  return Race()->play_mode == RaceData::kPlaySystemLink && stage_type != 1;
}

// ---- RaceResults

// Transition 0: the named animation 2 (3 when not shown) plays to its end.
bool RaceResultsIntro(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    RaceResults* results = Results();
    PlayNamed(g, results->movie, results->record.shown == 0 ? 3 : 2);
  }
  return Run(g, Results()->movie) == 0;
}

// Transition 1: the named animations 4, then 6 (7 when not shown), looped.
bool RaceResultsShow(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const uint32_t movie = Results()->movie;
    PlayLooped(g, movie, 4);
    PlayLooped(g, movie, Results()->record.shown != 0 ? 6 : 7);
  }
  Run(g, Results()->movie);
  return true;
}

// Transition 2: the loops finished, the named animation 5 plays to its end.
bool RaceResultsClose(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const uint32_t movie = Results()->movie;
    UiMovie* m = MovieAt(movie);
    UiMovieFinishNamed(g, m, 6);
    UiMovieFinishNamed(g, m, 7);
    UiMovieFinishNamed(g, m, 4);
    PlayNamed(g, movie, 5);
  }
  return Run(g, Results()->movie) == 0;
}

// The course names, built in the frame: a course past the table reads the
// frame's other words, as the game.
constexpr uint32_t kCourseNames[] = {396, 397, 398, 399, 402, 403, 405, 404, 410, 411, 412};

// The texts: titles, the time (at most 59:59.999), the course, the car and the
// place.
void RaceResultsSetTexts(Guest& g, RaceResults* results) {
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t names = frame.Local(80);
  for (uint32_t i = 0; i < std::size(kCourseNames); i++) {
    *guest::Element<u32_be>(names, i) = kCourseNames[i];
  }
  uint32_t time = results->record.time;
  const uint32_t movie = results->movie;
  if ((time & 0x7FFF0000) > (59u << 16)) {
    time = (time & 0x80000000) | (59u << 16) | (59u << 10) | 999;
  }
  for (uint32_t i = 0; i < 4; i++) {
    SetText(g, movie, 2 + i, 1977 + i);
  }
  SetText(g, movie, 6, 529, (time >> 16) & 0x7FFF, (time >> 10) & 0x3F, time & 0x3FF);
  SetText(g, movie, 7, *guest::Element<u32_be>(names, results->record.course));
  SetText(g, movie, 8, 1719 + results->record.car_id);
  const uint32_t place = results->record.place;
  if (place == 0) {
    SetText(g, movie, 9, 1986);
  } else if (place == 1) {
    SetText(g, movie, 9, 1987);
  } else if (place == 2) {
    SetText(g, movie, 9, 1988);
  } else if (place < 10) {
    SetText(g, movie, 9, 1985, place + 1);
  } else if (place == 10) {
    SetText(g, movie, 9, 1989);
  }
}

// Page 0: accept or back closes the screen.
uint32_t RaceResultsMainPage(Guest& g) {
  if (AcceptOrBack(g, PlayerEntry(0))) {
    g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
    GoPage(g, &Results()->pages, kDonePage, kClose, -1);
  }
  return 0;
}

// 1 once the screen is done; 0 while a transition runs. A page past the
// table calls a word of the game's frame: not kept.
uint32_t RaceResultsUpdate(Guest& g, RaceResults* results) {
  switch (int32_t(results->pages.page)) {
    case kWaitPage:
      return RaceResultsMainPage(g);
    case kDonePage:
      return 1;
  }
  return 0;
}

void RaceResultsDraw(Guest& g, RaceResults* results) {
  const int32_t step = results->pages.pending;
  if (step < 0) {
    Run(g, results->movie);
    return;
  }
  bool done = false;
  switch (step) {
    case kIntro:
      done = RaceResultsIntro(g, &results->pages.unknown_24);
      break;
    case kShow:
      done = RaceResultsShow(g, &results->pages.unknown_24);
      break;
    case kClose:
      done = RaceResultsClose(g, &results->pages.unknown_24);
      break;
  }
  FinishStep(g, &results->pages, done ? 1 : 0);
}

void RaceResultsOpen(Guest& g, RaceResults* results, const RaceResultsRecord* record) {
  results->record = *record;
  results->movie = FindMovieAddress(kResultsMovie);
  g.Call(sub_8211AD78, uint32_t(results->movie));  // UiMovie::ResetPose
  InitPages(g, &results->pages, kWaitPage);
  GoPage(g, &results->pages, kWaitPage, kIntro, kShow);
  RaceResultsSetTexts(g, results);
}

// ---- SplitResults

// Transition 0: the named animation by the mode and outcome plays to its end.
bool SplitResultsIntro(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const uint32_t movie = Split()->movie;
    const uint32_t outcome = Split()->outcome;
    int32_t named = -1;
    switch (uint32_t(Split()->mode)) {
      case 0:
        named = outcome < 3 ? int32_t(outcome) : -1;
        break;
      case 1:
        named = outcome == 0 ? 3 : outcome == 1 ? 4 : outcome == 2 ? 2 : -1;
        break;
      case 2:
        named = 5;
        break;
    }
    if (named != -1) {
      PlayNamed(g, movie, named);
    }
  }
  return Run(g, Split()->movie) == 0;
}

// Transition 1: the named animation 6, then one by the mode and outcome,
// looped.
bool SplitResultsShow(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const uint32_t movie = Split()->movie;
    PlayLooped(g, movie, 6);
    int32_t named = -1;
    switch (uint32_t(Split()->mode)) {
      case 0:
      case 1: {
        const uint32_t outcome = Split()->outcome;
        const int32_t first = Split()->mode == 0 ? 8 : 11;
        named = outcome < 2 ? first + int32_t(outcome) : outcome == 2 ? 10 : -1;
        break;
      }
      case 2:
        named = 13;
        break;
    }
    if (named != -1) {
      PlayLooped(g, movie, named);
    }
  }
  Run(g, Split()->movie);
  return true;
}

// Transition 2: the loops finished, the named animation 7 plays to its end.
bool SplitResultsClose(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const uint32_t movie = Split()->movie;
    for (const int32_t named : {8, 9, 10, 6, 11, 12, 13}) {
      UiMovieFinishNamed(g, MovieAt(movie), named);
    }
    PlayNamed(g, movie, 7);
  }
  return Run(g, Split()->movie) == 0;
}

// Page 0: in a link battle the screen closes 210 ticks after the other
// console answered; otherwise on accept or back from either player.
uint32_t SplitResultsMainPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 192);
  ActionMapperEntry* first = PlayerEntry(0);
  ActionMapperEntry* second = PlayerEntry(1);
  if (LinkBattle(CurrentStageType(g, frame.Local(80)))) {
    if (Global(kLinkAnswered) == 1) {
      const uint32_t ticks = Global(kLinkTicks) + 1;
      Global(kLinkTicks) = ticks;
      if (ticks > 210) {
        GoPage(g, &Split()->pages, kDonePage, kClose, -1);
      }
    }
    return 0;
  }
  if (AcceptOrBack(g, first) || AcceptOrBack(g, second)) {
    g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
    GoPage(g, &Split()->pages, kDonePage, kClose, -1);
  }
  return 0;
}

uint32_t SplitResultsUpdate(Guest& g, SplitResults* split) {
  switch (int32_t(split->pages.page)) {
    case kWaitPage:
      return SplitResultsMainPage(g);
    case kDonePage:
      return 1;
  }
  return 0;  // Past the table (the game calls a word of its frame).
}

// The result message: its id, the outcome and the race progress's +7244,
// written over the frame's bytes (the rest go as the stack held them) and sent
// to each other console (`send` 0x82149398 on the first tick, 0x821492C0 after).
void SendResult(Guest& g, uint32_t message, bool first_tick) {
  ResultMessage* m = At<ResultMessage>(message);
  m->id = kResultMessage;
  m->outcome = uint8_t(Split()->outcome);
  const uint32_t word = At<RaceProgress>(Global(kRaceProgress))->unknown_7244;
  m->value_low = uint8_t(word);
  m->value_high = uint8_t(word >> 24);
  m->value_middle = uint16_t(word >> 8);
  auto send = [&](uint32_t connection) {
    if (first_tick) {
      g.Call(sub_82149398, message, connection);
    } else {
      g.Call(sub_821492C0, message, connection);
    }
  };
  if (At<SystemLinkMode>(kSystemLinkMode)->list_in_use == 0) {
    send(At<LinkPeer>(kLinkPeerDefault)->connection);
    return;
  }
  // Read again after each send; the game's iterator checks only log.
  LinkPeers* peers = At<LinkPeers>(kLinkPeers);
  for (uint32_t peer = peers->begin; peer != peers->end; peer += sizeof(LinkPeer)) {
    send(At<LinkPeer>(peer)->connection);
  }
}

// A link battle's draw until the other console answers: the result goes out
// on every tick (past 900 the link is given up as lost); once answered the
// last racer's entry takes the outcome by this console's side.
void SplitResultsExchange(Guest& g, uint32_t frame) {
  const uint32_t ticks = Global(kLinkTicks);
  if (ticks > 900) {
    if (Global(kSignInState) == 0) {
      Global(kSignInState) = 1;
      Global(kSignInReason) = kLinkLostReason;
    }
    return;
  }
  SendResult(g, frame + (ticks == 0 ? 176 : 1456), ticks == 0);
  Global(kLinkTicks) = Global(kLinkTicks) + 1;
  const uint8_t side = *At<uint8_t>(kLinkSide);
  if (side == 255) {
    return;
  }
  if (At<SystemLinkMode>(kSystemLinkMode)->list_in_use == 0) {
    RaceEntries* entries = &Race()->entries;
    RaceEntry* entry = RaceEntriesAt(entries, int32_t(entries->unknown_381792) - 1);
    const uint8_t now = *At<uint8_t>(kLinkSide);
    if (now == 0) {
      entry->unknown_3924 = 1;
      Split()->outcome = 1;
    } else if (now == 1) {
      entry->unknown_3924 = 2;
      Split()->outcome = 0;
    } else {
      entry->unknown_3920 = 0;
      Split()->outcome = 2;
    }
  }
  Global(kLinkAnswered) = 1;
  Global(kLinkTicks) = 0;
  Global(kStandingStartWord) = 0;
}

void SplitResultsDraw(Guest& g, SplitResults* split) {
  guest::StackFrame frame(g.ctx, 2816);
  if (LinkBattle(CurrentStageType(g, frame.Local(96))) && Global(kLinkAnswered) == 0) {
    SplitResultsExchange(g, frame.Local(0));
    return;
  }
  const int32_t step = split->pages.pending;
  if (step < 0) {
    Run(g, split->movie);
    return;
  }
  bool done = false;
  switch (step) {
    case kIntro:
      done = SplitResultsIntro(g, &split->pages.unknown_24);
      break;
    case kShow:
      done = SplitResultsShow(g, &split->pages.unknown_24);
      break;
    case kClose:
      done = SplitResultsClose(g, &split->pages.unknown_24);
      break;
  }
  FinishStep(g, &split->pages, done ? 1 : 0);
}

void SplitResultsOpen(Guest& g, SplitResults* split, uint32_t outcome, uint32_t mode) {
  split->mode = mode;
  split->outcome = outcome;
  split->movie = FindMovieAddress(kSplitResultsMovie);
  g.Call(sub_8211AD78, uint32_t(split->movie));  // UiMovie::ResetPose
  InitPages(g, &split->pages, kWaitPage);
  GoPage(g, &split->pages, kWaitPage, kIntro, kShow);
  Global(kLinkTicks) = 0;
  Global(kLinkAnswered) = 0;
}

}  // namespace
}  // namespace game

using game::RaceResults;
using game::SplitResults;
using guest::At;
using guest::Guest;

#define SBX_RESULT_SCREENS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                    \
  if (!game::On()) {                      \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  Guest g(ctx, base);

// The transitions: r3 the step's started word; r3 = 1 when done.
extern "C" REX_FUNC(sub_8221CFB0) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221CFB0)
  ctx.r3.u64 = game::RaceResultsIntro(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8221D038) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D038)
  ctx.r3.u64 = game::RaceResultsShow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8221D108) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D108)
  ctx.r3.u64 = game::RaceResultsClose(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8221D650) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D650)
  ctx.r3.u64 = game::SplitResultsIntro(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8221D738) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D738)
  ctx.r3.u64 = game::SplitResultsShow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8221D8E8) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D8E8)
  ctx.r3.u64 = game::SplitResultsClose(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// RaceResults::SetTexts: r3 the screen.
extern "C" REX_FUNC(sub_8221D1B0) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D1B0)
  game::RaceResultsSetTexts(g, At<RaceResults>(ctx.r3.u32));
}

// The main pages: r3 = 0.
extern "C" REX_FUNC(sub_8221D3F8) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D3F8)
  ctx.r3.u64 = game::RaceResultsMainPage(g);
}

extern "C" REX_FUNC(sub_8221D9C0) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D9C0)
  ctx.r3.u64 = game::SplitResultsMainPage(g);
}

// Update and Draw: r3 the screen; Update's r3 = 1 once done.
extern "C" REX_FUNC(sub_8221D4B8) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D4B8)
  ctx.r3.u64 = game::RaceResultsUpdate(g, At<RaceResults>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8221D358) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D358)
  game::RaceResultsDraw(g, At<RaceResults>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8221DB40) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221DB40)
  ctx.r3.u64 = game::SplitResultsUpdate(g, At<SplitResults>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8221DC30) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221DC30)
  game::SplitResultsDraw(g, At<SplitResults>(ctx.r3.u32));
}

// RaceResults::Open: r3 the screen, r4 its record. SplitResults::Open: r3 the
// screen, r4 the outcome, r5 the mode.
extern "C" REX_FUNC(sub_8221D518) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221D518)
  game::RaceResultsOpen(g, At<RaceResults>(ctx.r3.u32), At<game::RaceResultsRecord>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8221DBA0) {
  SBX_RESULT_SCREENS_FALLBACK(sub_8221DBA0)
  game::SplitResultsOpen(g, At<SplitResults>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}
