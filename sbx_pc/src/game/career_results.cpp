// The career results (CareerResults, UI movie 6; --native_race_screens): a
// career race's prize money, page by page (the result, the figures, the
// streak's bonus, then each penalty), the money adding up as they show.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/units.h"

#include <iterator>

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Element;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

constexpr uint32_t kCareerResults = 0x826C7FA8;  // [it] the results.
constexpr uint32_t kResultsMovie = 6;
constexpr float kNoPenalty = 0.0f;  // 0x82000A24
constexpr float kShown = 1.0f;      // 0x82000A20

constexpr int32_t kLiveScene = -1;
constexpr int32_t kFiguresScene = 4;
constexpr int32_t kBonusScene = 5;
constexpr int32_t kPenaltyScene = 6;
constexpr int32_t kEntryScene = 7;

// Strings.
constexpr uint32_t kFigureLabels = 1970;  // + the label.
constexpr uint32_t kYen = 2052;
constexpr uint32_t kBonusRate = 1984;
constexpr uint32_t kPenaltyRate = 2053;

enum Page : int32_t { kStartPage = 0, kFirstPage = 1, kBonusPage = 2, kPenaltyPage = 3, kDonePage = 4 };
enum Step : int32_t {
  kIntro = 0,
  kShow = 1,
  kToBonus = 2,
  kToPenalty = 3,
  kBonusToPenalty = 4,
  kNextPenalty = 5,
  kCloseFromFirst = 6,
  kCloseFromBonus = 7,
  kCloseFromPenalty = 8,
};

constexpr uint32_t kAcceptSound = 0;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
CareerResults* Results() { return At<CareerResults>(Global(kCareerResults)); }
uint32_t Movie() { return Results()->movie; }

MovieGroup* Group(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }
MovieGroup* FindGroup(uint32_t movie, int32_t scene, int32_t index) {
  return Group(UiMovieFindNode(MovieAt(movie), scene, index));
}

// A sum of the record's words as the game adds them, 0 when negative.
int32_t AtLeastZero(int32_t value) { return value < 0 ? 0 : value; }
int32_t Add(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }

// UiMovie::SetText on a scene's child, its one argument (a double's bits for a float).
void SetResultsText(Guest& g, uint32_t movie, int32_t scene, int32_t child, uint32_t string,
             uint64_t argument = 0) {
  g.Call(sub_8211C3C8, movie, scene, child, string, argument, 0u, 0u, 0u);  // UiMovie::SetText
}

// UiMovie::SetNumberText on a scene's child.
void SetNumber(Guest& g, uint32_t movie, int32_t scene, int32_t child, int32_t value) {
  g.Call(sub_8211C908, movie, scene, child, uint32_t(value));  // UiMovie::SetNumberText
}

// The same on a node.
void SetNodeText(Guest& g, uint32_t movie, MovieNode* node, uint32_t string, uint64_t argument = 0) {
  g.Call(sub_8211C9B0, movie, node, string, argument, 0u, 0u, 0u, 0u);  // UiMovie::SetNodeText
}
void SetNodeNumber(Guest& g, uint32_t movie, MovieNode* node, int32_t value) {
  g.Call(sub_8211CBE0, movie, node, uint32_t(value));  // UiMovie::SetNodeNumberText
}

// The result's animation (0 won, 1 tie, 2 lost); -1 past them.
int32_t ByResult(int32_t first) {
  const uint32_t result = Results()->prize.result;
  return result < 3 ? first + int32_t(result) : -1;
}

// Accept or back on player 0's buttons (pressed this tick).
bool AcceptOrBack(Guest& g) {
  constexpr uint32_t kPressedSlot = 10;
  const uint32_t index = *At<u32_be>(kPlayerEntryIndex);
  ActionMapperEntry* entry = Element<ActionMapperEntry>(kMapperEntries, index);
  auto pressed = [&](uint32_t action) {
    return entry->disabled != 1 &&
           (g.CallVirtual(entry->mapper.get(), kPressedSlot, action) & 0xFF) != 0;
  };
  return pressed(kMenuAccept) || pressed(kMenuCancel);
}

void Go(int32_t page, int32_t step) { ScreenPagesGo(&Results()->pages, page, step, -1); }

// A penalty's labels, rate and money on one of the entry's two rows.
void ShowPenaltyRow(Guest& g, uint32_t movie, MovieGroup* row, float factor, int32_t money,
                    int32_t total) {
  SetNodeText(g, movie, Child(row, 10), 1975);
  SetNodeText(g, movie, Child(row, 11), 1976);
  SetNodeText(g, movie, Child(row, 12), 1974);
  SetNodeText(g, movie, Child(row, 4), 1983);
  SetNodeText(g, movie, Child(row, 5), kYen);
  SetNodeText(g, movie, Child(row, 6), kYen);
  SetNodeText(g, movie, Child(row, 7), kPenaltyRate, FloatArgument(float(units::ShownSpeed(double(factor)))));
  SetNodeNumber(g, movie, Child(row, 8), money);
  SetNodeNumber(g, movie, Child(row, 9), total);
}

// The penalty scene: its labels, a penalty's rate and money and the total.
void ShowPenaltyScene(Guest& g, uint32_t movie, float factor, int32_t money, int32_t total) {
  SetResultsText(g, movie, kPenaltyScene, 10, 1975);
  SetResultsText(g, movie, kPenaltyScene, 11, 1976);
  SetResultsText(g, movie, kPenaltyScene, 12, 1974);
  SetResultsText(g, movie, kPenaltyScene, 4, 1983);
  SetResultsText(g, movie, kPenaltyScene, 5, kYen);
  SetResultsText(g, movie, kPenaltyScene, 6, kYen);
  SetResultsText(g, movie, kPenaltyScene, 7, kPenaltyRate, FloatArgument(float(units::ShownSpeed(double(factor)))));
  SetNumber(g, movie, kPenaltyScene, 8, money);
  SetNumber(g, movie, kPenaltyScene, 9, total);
}

// CareerResults::SetTexts: the figures, the bonus and the first penalty
// scenes' texts, each with the money so far.
void SetTexts(Guest& g, CareerResults* results) {
  const CareerPrize& prize = results->prize;
  const uint32_t movie = results->movie;
  const int32_t after_figures = AtLeastZero(Add(prize.with_bonus, prize.money));
  MovieGroup* labels = FindGroup(movie, kFiguresScene, 0);
  for (int32_t i = 0; i < labels->child_count; i++) {
    SetResultsText(g, movie, kFiguresScene, labels->first_child + i, kFigureLabels + uint32_t(i));
  }
  MovieGroup* yen = FindGroup(movie, kFiguresScene, 2);
  for (int32_t i = 0; i < yen->child_count; i++) {
    SetResultsText(g, movie, kFiguresScene, yen->first_child + i, kYen);
  }
  SetNumber(g, movie, kFiguresScene, 8, prize.opponents);
  SetNumber(g, movie, kFiguresScene, 9, prize.distance);
  SetResultsText(g, movie, kFiguresScene, 10, kBonusRate, FloatArgument(prize.streak_bonus));
  SetNumber(g, movie, kFiguresScene, 11, prize.with_bonus);
  SetNumber(g, movie, kFiguresScene, 12, after_figures);

  const int32_t after_items = AtLeastZero(Add(Add(prize.with_bonus, prize.money), prize.items));
  SetResultsText(g, movie, kBonusScene, 5, 1974);
  MovieGroup* bonus_yen = FindGroup(movie, kBonusScene, 3);
  for (int32_t i = 0; i < bonus_yen->child_count; i++) {
    SetResultsText(g, movie, kBonusScene, bonus_yen->first_child + i, kYen);
  }
  SetNumber(g, movie, kBonusScene, 6, prize.items);
  SetNumber(g, movie, kBonusScene, 7, after_items);

  const CareerPrize::Penalty& first = prize.penalties[0];
  const int32_t after_penalty =
      AtLeastZero(Add(Add(Add(prize.with_bonus, prize.money), first.money), prize.items));
  ShowPenaltyScene(g, movie, first.factor, first.money, after_penalty);
}

// CareerResults::SetEntry: the penalty shown and the next one on the entry
// scene's two rows and the penalty scene; the next one's money added.
void SetEntry(Guest& g, CareerResults* results) {
  const int32_t shown = results->penalties_shown;
  const CareerPrize::Penalty now = *Element<CareerPrize::Penalty>(
      guest::AddressOf(results->prize.penalties), uint32_t(shown));
  const CareerPrize::Penalty next = *Element<CareerPrize::Penalty>(
      guest::AddressOf(results->prize.penalties), uint32_t(shown + 1));
  const uint32_t movie = results->movie;
  MovieGroup* first_row = FindGroup(movie, kEntryScene, 0);
  MovieGroup* second_row = FindGroup(movie, kEntryScene, 1);
  ShowPenaltyRow(g, movie, first_row, now.factor, now.money, results->total);
  const int32_t total = Add(results->total, next.money);
  ShowPenaltyRow(g, movie, second_row, next.factor, next.money, total);
  ShowPenaltyScene(g, movie, next.factor, next.money, Add(results->total, next.money));
  results->total = Add(results->total, next.money);
}

// ---- Steps (the step's started word; true once it has ended)

bool Intro(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    const int32_t animation = ByResult(0);
    if (animation != -1) {
      PlayAnimation(g, Movie(), kLiveScene, animation);
    }
  }
  return RunScreenMovie(g, Movie()) == 0;
}

// The page's loop and the result's.
bool Show(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    PlayAnimation(g, Movie(), kLiveScene, 3);
    LoopAnimation(g, Movie(), kLiveScene, 3);
    const int32_t animation = ByResult(11);
    if (animation != -1) {
      PlayAnimation(g, Movie(), kLiveScene, animation);
      LoopAnimation(g, Movie(), kLiveScene, animation);
    }
  }
  RunScreenMovie(g, Movie());
  return true;
}

// The result's loop finished, the next page's animation played.
bool ToPage(Guest& g, u32_be* started, int32_t animation) {
  if (*started == 0) {
    *started = 1;
    const int32_t result = ByResult(11);
    if (result != -1) {
      FinishAnimation(g, Movie(), kLiveScene, result);
    }
    PlayAnimation(g, Movie(), kLiveScene, animation);
  }
  return RunScreenMovie(g, Movie()) == 0;
}
bool ToBonus(Guest& g, u32_be* started) { return ToPage(g, started, 7); }
bool ToPenalty(Guest& g, u32_be* started) { return ToPage(g, started, 8); }

bool BonusToPenalty(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    PlayAnimation(g, Movie(), kLiveScene, 9);
  }
  return RunScreenMovie(g, Movie()) == 0;
}

// The next penalty set and slid in; once it ends the entry rows' fades are
// reset (row 6 shown, row 7 hidden).
bool NextPenalty(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    PlayAnimation(g, Movie(), kLiveScene, 10);
    SetEntry(g, Results());
    Results()->penalties_shown = Results()->penalties_shown + 1;
  }
  const bool done = RunScreenMovie(g, Movie()) == 0;
  if (done) {
    UiMovieFindNode(MovieAt(Movie()), kLiveScene, 6)->alpha = kShown;
    UiMovieFindNode(MovieAt(Movie()), kLiveScene, 7)->alpha = kNoPenalty;
  }
  return done;
}

// The page's loop finished and the close played: from the first page the
// result's loop finished too.
bool CloseFromFirst(Guest& g, u32_be* started) {
  if (*started == 0) {
    *started = 1;
    FinishAnimation(g, Movie(), kLiveScene, 3);
    const int32_t result = ByResult(11);
    if (result != -1) {
      FinishAnimation(g, Movie(), kLiveScene, result);
    }
    PlayAnimation(g, Movie(), kLiveScene, 4);
  }
  return RunScreenMovie(g, Movie()) == 0;
}

bool Close(Guest& g, u32_be* started, int32_t animation) {
  if (*started == 0) {
    *started = 1;
    FinishAnimation(g, Movie(), kLiveScene, 3);
    PlayAnimation(g, Movie(), kLiveScene, animation);
  }
  return RunScreenMovie(g, Movie()) == 0;
}
bool CloseFromBonus(Guest& g, u32_be* started) { return Close(g, started, 5); }
bool CloseFromPenalty(Guest& g, u32_be* started) { return Close(g, started, 6); }

using StepFunction = bool (*)(Guest& g, u32_be* started);
constexpr StepFunction kSteps[] = {Intro,          Show,           ToBonus,
                                   ToPenalty,      BonusToPenalty, NextPenalty,
                                   CloseFromFirst, CloseFromBonus, CloseFromPenalty};
static_assert(std::size(kSteps) == kCloseFromPenalty + 1);

// ---- Pages (1 once done)

uint32_t StartPage() {
  Go(kFirstPage, kShow);
  return 0;
}

// The first page: on to the items' bonus, the penalty, or the close.
uint32_t FirstPage(Guest& g) {
  CareerResults* results = Results();
  if (!AcceptOrBack(g)) {
    return 0;
  }
  g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
  if (results->prize.items > 0) {
    Go(kBonusPage, kToBonus);
  } else if (results->prize.penalties[0].factor > kNoPenalty) {
    Go(kPenaltyPage, kToPenalty);
  } else {
    Go(kDonePage, kCloseFromFirst);
  }
  return 0;
}

uint32_t BonusPage(Guest& g) {
  CareerResults* results = Results();
  if (!AcceptOrBack(g)) {
    return 0;
  }
  g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
  if (results->prize.penalties[0].factor > kNoPenalty) {
    Go(kPenaltyPage, kBonusToPenalty);
  } else {
    Go(kDonePage, kCloseFromBonus);
  }
  return 0;
}

// The penalties one by one, then the close.
uint32_t PenaltyPage(Guest& g) {
  const int32_t count = Results()->prize.penalty_count;
  if (!AcceptOrBack(g)) {
    return 0;
  }
  g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
  if (count > Results()->penalties_shown) {
    Go(kPenaltyPage, kNextPenalty);
  } else {
    Go(kDonePage, kCloseFromPenalty);
  }
  return 0;
}

}  // namespace

// The prize copied in, the movie reset, the texts set, the total from the
// figures; the result's picture on node 8.
void CareerResultsOpen(Guest& g, CareerResults* results, const CareerPrize* prize) {
  g.Call(sub_8258CB90, results, prize, uint32_t(sizeof(CareerPrize)));  // memcpy
  results->movie = ScreenMovieById(kResultsMovie);
  g.Call(sub_8211AD78, uint32_t(results->movie));  // UiMovie::ResetPose
  ScreenPagesInit(&results->pages, 1);
  ScreenPagesGo(&results->pages, kStartPage, kIntro, -1);
  SetTexts(g, results);
  const CareerPrize& p = results->prize;
  const int32_t total = Add(Add(Add(p.penalties[0].money, p.money), p.items), p.with_bonus);
  results->total = AtLeastZero(total);
  results->penalties_shown = 0;
  MoviePicture* picture =
      reinterpret_cast<MoviePicture*>(UiMovieFindNode(MovieAt(Movie()), kLiveScene, 8));
  const uint32_t result = Results()->prize.result;
  if (result < 3) {
    picture->texture_entry = result;
  }
}

uint32_t CareerResultsUpdate(Guest& g, CareerResults* results) {
  switch (results->pages.page) {
    case kStartPage:
      return StartPage();
    case kFirstPage:
      return FirstPage(g);
    case kBonusPage:
      return BonusPage(g);
    case kPenaltyPage:
      return PenaltyPage(g);
    case kDonePage:
      return 1;
  }
  return 0;  // -1, or past the table (the game calls a word of its frame).
}

// The running step, or the movie.
void CareerResultsDraw(Guest& g, CareerResults* results) {
  const int32_t step = results->pages.pending;
  if (step < 0) {
    RunScreenMovie(g, results->movie);
  } else if (step < int32_t(std::size(kSteps))) {
    const bool done = kSteps[step](g, &results->pages.unknown_24);
    ScreenPagesFinish(&results->pages, done);
  }
}

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_CAREER_RESULTS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                    \
  if (!game::On()) {                      \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  Guest g(ctx, base);

// The steps: r3 the step's started word; r3 = 1 once ended.
extern "C" REX_FUNC(sub_82216EE0) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82216EE0)
  ctx.r3.u64 = game::Intro(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82216F80) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82216F80)
  ctx.r3.u64 = game::Show(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217290) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217290)
  ctx.r3.u64 = game::ToBonus(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217348) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217348)
  ctx.r3.u64 = game::ToPenalty(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217400) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217400)
  ctx.r3.u64 = game::BonusToPenalty(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217DB8) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217DB8)
  ctx.r3.u64 = game::NextPenalty(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_822170A8) {
  SBX_CAREER_RESULTS_FALLBACK(sub_822170A8)
  ctx.r3.u64 = game::CloseFromFirst(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217170) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217170)
  ctx.r3.u64 = game::CloseFromBonus(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82217200) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217200)
  ctx.r3.u64 = game::CloseFromPenalty(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// The pages: r3 = 1 once done.
extern "C" REX_FUNC(sub_82216EA0) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82216EA0)
  ctx.r3.u64 = game::StartPage();
}

extern "C" REX_FUNC(sub_82217738) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217738)
  ctx.r3.u64 = game::FirstPage(g);
}

extern "C" REX_FUNC(sub_82217820) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217820)
  ctx.r3.u64 = game::BonusPage(g);
}

extern "C" REX_FUNC(sub_822178F0) {
  SBX_CAREER_RESULTS_FALLBACK(sub_822178F0)
  ctx.r3.u64 = game::PenaltyPage(g);
}

// SetTexts and SetEntry: r3 the results.
extern "C" REX_FUNC(sub_82217478) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217478)
  game::SetTexts(g, At<game::CareerResults>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_822179C0) {
  SBX_CAREER_RESULTS_FALLBACK(sub_822179C0)
  game::SetEntry(g, At<game::CareerResults>(ctx.r3.u32));
}

// Open: r3 the results, r4 the prize. Update: r3 = 1 once done. Draw.
extern "C" REX_FUNC(sub_82217E98) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217E98)
  game::CareerResultsOpen(g, At<game::CareerResults>(ctx.r3.u32), At<game::CareerPrize>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82217D38) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217D38)
  ctx.r3.u64 = game::CareerResultsUpdate(g, At<game::CareerResults>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82217FA0) {
  SBX_CAREER_RESULTS_FALLBACK(sub_82217FA0)
  game::CareerResultsDraw(g, At<game::CareerResults>(ctx.r3.u32));
}
