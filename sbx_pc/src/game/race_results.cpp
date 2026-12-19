// The type 9 mode's screens after a career day (--native_race_screens):
// today's result (the day's and the career's counts, UI movie 27) and
// today's event's set-up and unload (the unlocks, UI movie 0).

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/strings.h"
#include "game/data_tables.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/game_modes.h"
#include "game/race_states.h"
#include "game/sound_layer.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

#include <bit>

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// ---- Shared by the screens

// A screen machine's words after its table.
u32_be& MovieLoaded(ScreenMachine* machine) { return machine->unknown_9608[0]; }
u32_be& WaitsForOpen(ScreenMachine* machine) { return machine->unknown_9608[1]; }  // Loads, then waits in 9.
u32_be& DeletesMovie(ScreenMachine* machine) { return machine->unknown_9608[2]; }  // On unload.

enum ScreenState : uint32_t {
  kLoadMovie = 1,
  kOpen = 4,
  kLeaving = 7,
  kDormant = 9,
  kUnloaded = 10,
};

constexpr uint32_t kMemRelease = 0x8000;

void Free(Guest& g, uint32_t global) {
  g.Call(sub_82292D70, uint32_t(*At<u32_be>(global)), 0u, kMemRelease);  // VirtualFree
}

// A screen's page object, as the screens' Create sets it up.
ScreenPages* NewPages(Guest& g, uint32_t global) {
  const uint32_t address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(global) = address;
  ScreenPages* pages = At<ScreenPages>(address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;
  return pages;
}

// A screen's menu: rows 0 to `last_row`.
void NewMenu(Guest& g, uint32_t global, int32_t last_row) {
  const uint32_t address = AllocPages(g, sizeof(MenuCursor));
  *At<u32_be>(global) = address;
  MenuCursor* menu = At<MenuCursor>(address);
  menu->first_row = 0;
  menu->wraps = 0;
  menu->row = 0;
  menu->previous_row = 0;
  menu->last_row = last_row;
  menu->moved = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
}

// UiMovie::SetText: r7 on are the string's arguments (0 where none).
void SetText(Guest& g, UiMovie* movie, int32_t node, uint32_t string, uint64_t argument = 0) {
  g.Call(sub_8211C3C8, movie, -1, node, string, argument, 0u, 0u, 0u);
}

void SetFloatText(Guest& g, UiMovie* movie, int32_t node, uint32_t string, float value) {
  const double argument = value;
  g.ctx.f1.f64 = argument;
  SetText(g, movie, node, string, std::bit_cast<uint64_t>(argument));
}

void SetNumberText(Guest& g, UiMovie* movie, int32_t node, uint32_t number) {
  g.Call(sub_8211C908, movie, -1, node, number);  // UiMovie::SetNumberText
}

constexpr uint32_t kNumberString = 8;
constexpr uint32_t kPercentString = 437;
constexpr uint32_t kAcceptSound = 0;

// The screen fades' pass counts in the image.
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;

int32_t FadePasses(uint32_t address) { return int32_t(*At<i32_be>(address)); }

// ---- Today's result

constexpr int32_t kResultMovie = 27;
constexpr uint32_t kResultAsset = 22577;

constexpr uint32_t kResultPages = 0x8280F0D0;
constexpr uint32_t kResultMenu = 0x8280F0D4;
constexpr uint32_t kResultData = 0x8280F0D8;


constexpr int32_t kNoMovieQueued = -1;
constexpr uint32_t kGarageMode = 2;
constexpr uint32_t kType9Mode = 13;

enum ResultPage : int32_t { kWaitPage = 0, kLeavePage = 1 };
enum ResultStep : int32_t { kIntroStep = 0, kShowStep = 1, kFadeOutStep = 2 };

// Messages to the type 9 mode.
constexpr uint32_t kLeaveMessage = 4;
constexpr uint32_t kResultDoneMessage = 5;

ScreenPages* ResultPages() { return At<ScreenPages>(*At<u32_be>(kResultPages)); }
TodaysResultData* ResultData() { return At<TodaysResultData>(*At<u32_be>(kResultData)); }

// TodaysResult::QueueMovie (sub_82258098): the movie the career queued, then
// the garage.
void QueueCareerMovie(Guest& g) {
  SaveData* save = SaveDataOf(0);
  BootMovies* list = At<BootMovies>(kBootMovies);
  for (u32_be& movie : list->movies) {
    movie = BootMovies::kEnd;
  }
  list->next_mode = kType9Mode;
  list->index = 0;
  list->skippable = 1;
  list->movies[0] = uint32_t(int32_t(save->unknown_119900));
  save->unknown_119900 = kNoMovieQueued;
  list->next_mode = kGarageMode;
  g.Call(sub_82116418, save);
}

// TodaysResult::ReadDay (sub_82257E98): the day's and career's counts into
// the data; then Career::NextDay.
void ReadDay(Guest& g) {
  // The game reads copies in its frame: the career's stats, then from that
  // copy the day's block and the word after it.
  constexpr uint32_t kDayCopyBytes = sizeof(DayResults) + 4;
  guest::StackFrame frame(g.ctx, 11040);
  SaveData* save = SaveDataOf(0);
  const uint32_t stats_copy = frame.Local(4944);
  const uint32_t day_copy = frame.Local(96);
  g.Call(sub_8258CB90, stats_copy, &save->stats, uint32_t(sizeof(SaveStats)));  // memcpy
  g.Call(sub_8258CB90, day_copy, AddressOf(&At<SaveStats>(stats_copy)->day_block),
         kDayCopyBytes);  // memcpy
  const SaveStats& stats = *At<SaveStats>(stats_copy);
  const DayResults* today = At<DayResults>(day_copy);
  const int32_t day = save->day;
  ResultData()->mode = save->mode;
  ResultData()->weekday = day - day / 7 * 7;
  ResultData()->day = day > 999 ? 999 : day;

  ResultData()->day_counts[0] = int16_t(today->wins);
  ResultData()->day_counts[1] = int16_t(today->unknown_14);
  ResultData()->day_counts[2] = int16_t(today->unknown_16);
  if (today->wins == 0) {
    ResultData()->day_win_rate = 0.0f;
  } else {
    ResultData()->day_win_rate = float(int16_t(today->wins)) / float(int16_t(today->races)) * 100.0f;
  }
  // DayResults::WinStreak and Word4832 read the day's copy.
  ResultData()->win_streak = int16_t(g.Call(sub_821104A8, day_copy));
  ResultData()->unknown_28 = g.Call(sub_821104C8, day_copy);

  ResultData()->career_counts[0] = int16_t(stats.wins);
  ResultData()->career_counts[1] = int16_t(stats.unknown_14);
  ResultData()->career_counts[2] = int16_t(stats.unknown_16);
  if (stats.wins == 0) {
    ResultData()->career_win_rate = 0.0f;
  } else {
    ResultData()->career_win_rate = float(int16_t(stats.wins)) / float(int16_t(stats.race_count_22)) * 100.0f;
  }
  ResultData()->unknown_48 = int16_t(stats.unknown_5968);
  ResultData()->money = save->unknown_6116;
  g.Call(sub_82116C58, SaveDataOf(0));  // Career::NextDay

  const u32_be* name = reinterpret_cast<const u32_be*>(&save->unknown_8);
  for (int i = 0; i < 5; i++) {
    ResultData()->name[i] = name[i];
  }
}

// TodaysResult::SetTexts (sub_82258758)
void SetResultTexts(Guest& g) {
  UiMovie* movie = FindMovie(kResultMovie);
  struct Label {
    int32_t node;
    uint32_t string;
  };
  static constexpr Label kLabels[] = {
      {29, 284}, {30, 285}, {31, 286}, {32, 287}, {33, 288}, {34, 292},
      {35, 295}, {16, 296}, {43, 436}, {51, 436}, {40, 297}, {48, 297},
  };
  for (const Label& label : kLabels) {
    SetText(g, movie, label.node, label.string);
  }
  SetText(g, movie, 15, kNumberString, uint32_t(int32_t(ResultData()->day)));
  SetText(g, movie, 14, 465 + ResultData()->weekday);
  for (int i = 0; i < 3; i++) {
    SetText(g, movie, 36 + i, kNumberString, uint32_t(int32_t(ResultData()->day_counts[i])));
  }
  SetFloatText(g, movie, 39, kPercentString, ResultData()->day_win_rate);
  SetText(g, movie, 41, kNumberString, uint32_t(int32_t(ResultData()->win_streak)));
  SetNumberText(g, movie, 42, ResultData()->unknown_28);
  for (int i = 0; i < 3; i++) {
    SetText(g, movie, 44 + i, kNumberString, uint32_t(int32_t(ResultData()->career_counts[i])));
  }
  SetFloatText(g, movie, 47, kPercentString, ResultData()->career_win_rate);
  SetText(g, movie, 49, kNumberString, uint32_t(int32_t(ResultData()->unknown_48)));
  SetNumberText(g, movie, 50, ResultData()->money);
  g.Call(sub_8211DAF0, movie, -1, 7, ResultData()->name);  // UiMovie::SetChildNameText
}

// TodaysResult::SetUpMovie (sub_82258BD0): the texts, two nodes hidden, two
// pictures on their first frame.
void SetUpResultMovie(Guest& g) {
  UiMovie* movie = FindMovie(kResultMovie);
  SetResultTexts(g);
  ResultData()->movie_set_up = 1;
  UiMovieFindNode(movie, 1, 1)->visible = 0;
  UiMovieFindNode(movie, 1, 2)->visible = 0;
  MovieNode* first = UiMovieFindNode(movie, 1, 4);
  MovieNode* second = UiMovieFindNode(movie, 1, 5);
  SetPictureFrame(first, 0);
  SetPictureFrame(second, 0);
}

// TodaysResult::Create (sub_82258118): the blocks; loads the movie now or
// waits closed.
void CreateResult(Guest& g, ScreenMachine* machine) {
  MovieLoaded(machine) = 0;
  NewPages(g, kResultPages);
  NewMenu(g, kResultMenu, 4);
  const uint32_t data = AllocPages(g, 68);
  *At<u32_be>(kResultData) = data;
  At<TodaysResultData>(data)->movie_set_up = 0;
  machine->machine.state = WaitsForOpen(machine) != 0 ? kLoadMovie : kDormant;
}

// TodaysResult::Destroy (sub_82258220): the next mode by whether a movie was
// queued, and the blocks freed.
void DestroyResult(Guest& g, ScreenMachine* machine) {
  machine->machine.state = ResultData()->movie_queued != 0 ? 20 : 13;
  Free(g, kResultPages);
  Free(g, kResultMenu);
  Free(g, kResultData);
  *At<u32_be>(kResultPages) = 0;
  *At<u32_be>(kResultMenu) = 0;
  *At<u32_be>(kResultData) = 0;
}

// TodaysResult::WaitForMovie (sub_822582A8)
void WaitForResultMovie(ScreenMachine* machine) {
  if (MovieLoaded(machine) == 0 && UiMoviesIsLoaded(kResultMovie)) {
    MovieLoaded(machine) = 1;
  }
  if (MovieLoaded(machine) != 0) {
    machine->machine.state = WaitsForOpen(machine) != 0 ? kDormant : kOpen;
  }
}

// TodaysResult::WaitPage (sub_82258328): accept fades out and leaves.
void ResultWaitPage(Guest& g) {
  if (g.Call(sub_821843C8, uint32_t(*At<u32_be>(kResultMenu)), kMenuAccept) == 0) {  // MenuCursor::Pressed
    return;
  }
  StartTransition(ResultPages(), kFadeOutStep, -1, kLeavePage);
  g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
}

// TodaysResult::LeavePage (sub_822584A8): the career's movie queued when it
// has one, the race event freed.
void ResultLeavePage(Guest& g, MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, kResultDoneMessage);
  uint32_t queued = 0;
  if (SaveDataOf(0)->unknown_119900 != kNoMovieQueued) {
    QueueCareerMovie(g);
    queued = 1;
  }
  ResultData()->movie_queued = queued;
  g.Call(sub_82143780);  // RaceEvent::Destroy
}

// TodaysResult::Unload (sub_82258398)
void UnloadResult(Guest& g, ScreenMachine* machine) {
  UiMovieFinishAll(g, FindMovie(kResultMovie));
  if (DeletesMovie(machine) != 0) {
    UiMoviesDelete(g, kResultMovie);
    MovieLoaded(machine) = 0;
  }
}

// TodaysResult::Leave (sub_82258400)
void LeaveResult(Guest& g, ScreenMachine* machine, MessageDispatcher* dispatcher) {
  machine->machine.state = kLeaving;
  UiMovieFinishAll(g, FindMovie(kResultMovie));
  UiMoviesDelete(g, kResultMovie);
  QueueMessage(dispatcher, kLeaveMessage);
}

// TodaysResult::Intro (sub_82258550): animation 5 with the fade in.
bool ResultIntro(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kResultMovie);
  if (*started == 0) {
    g.Call(sub_8211DC88, movie, 5, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
    ScreenFadesFadeIn(FadePasses(kFadeInPasses), 0, 0, 0, 0);
    *started = 1;
  }
  return g.Call(sub_8211E378, movie, 0u) == 0;  // UiMovie::Run
}

// TodaysResult::ShowLoop (sub_82258600): animation 4 looping; done at once.
bool ResultShowLoop(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kResultMovie);
  if (*started == 0) {
    g.Call(sub_8211DC88, movie, 4, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
    UiMovieMoveNamedAnimation(movie, 4, true);
    *started = 1;
  }
  g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  return true;
}

// TodaysResult::FadeOut (sub_82258698): the loop finished, the fade out; done
// once both fades are.
bool ResultFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kResultMovie);
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 4);
    ScreenFadesFadeOut(FadePasses(kFadeOutPasses), 0, 0, 0, 0);
    *started = 1;
  }
  g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  return FadesDone();
}

// TodaysResult::Draw (sub_82258A40)
void DrawResult(Guest& g, MessageDispatcher* dispatcher) {
  switch (ResultPages()->page) {
    case kWaitPage:
      ResultWaitPage(g);
      break;
    case kLeavePage:
      ResultLeavePage(g, dispatcher);
      break;
  }
}

// TodaysResult::Update (sub_82258AA0): the step; the movie runs on its own
// except on the leave page.
void UpdateResult(Guest& g) {
  UiMovie* movie = FindMovie(kResultMovie);
  const bool stepped = StepPages(kResultPages, [&](int32_t step, u32_be* started) {
    switch (step) {
      case kIntroStep:
        return ResultIntro(g, started);
      case kShowStep:
        return ResultShowLoop(g, started);
      case kFadeOutStep:
        return ResultFadeOut(g, started);
    }
    return false;  // Past the table (the original calls a word of its frame).
  });
  if (!stepped && ResultPages()->page != kLeavePage) {
    g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  }
}

// TodaysResult::Start (sub_82258C78): the day read, the movie set up, the
// intro then the loop, then the wait page.
void StartResult(Guest& g) {
  {
    guest::StackFrame frame(g.ctx, 96);  // The game's frame, so ReadDay's copies sit where its do.
    ReadDay(g);
  }
  SetUpResultMovie(g);
  StartTransition(ResultPages(), kIntroStep, kShowStep, kWaitPage);
}

// TodaysResult::InitStates (sub_82258CD0)
constexpr Transition kResultTransitions[] = {
    {0, 1, 0x82258118, 0},        // Create
    {1, 1, 0x82257E88, 2},        // OpenMovie
    {2, 1, 0x822582A8, 0},        // WaitForMovie
    {4, 1, 0x82258C78, 5},        // Start
    {5, 1, 0x82258A40, 0},        // Draw
    {5, 0, 0x82258AA0, 0},        // Update
    {10, 4, 0x82258400, 0},       // Leave
    {5, 5, 0x82258398, 8},        // Unload
    {8, 3, 0x82258318, 0},        // Unloaded
    {9, 6, 0x821BA140, 0},        // ScreenMachine::Reenter
    {5, 4, 0x82258400, 0},        // Leave
    {9, 4, 0x82258400, 0},        // Leave
    {7, 4, 0x82258220, 6},        // Destroy
};


// ---- Today's event

constexpr int32_t kEventMovie = 0;
constexpr uint32_t kEventAsset = 22544;
constexpr uint32_t kEventData = 0x8280F0E4;

constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kEventSoundBank = 1;
constexpr uint32_t kEventSoundCue = 2;

// Messages to the type 9 mode.
constexpr uint32_t kReenterResultMessage = 6;

TodaysEventData* EventData() { return At<TodaysEventData>(*At<u32_be>(kEventData)); }

// TodaysEvent::ImagesLoadedA and B (sub_82259A70, sub_82259AB8)
bool ImagesLoaded(const EventImageList& list) {
  for (uint32_t i = 0; i < list.count; i++) {
    if (*At<u32_be>(list.images[i]) == 0) {
      return false;
    }
  }
  return true;
}

// TodaysEvent::Unload (sub_82259BC8): the movie's two textures put back.
void UnloadEvent(Guest& g, ScreenMachine* machine) {
  UiMovie* movie = FindMovie(kEventMovie);
  if (AddressOf(movie) != 0) {
    UiMovieFinishAll(g, movie);
    At<u32_be>(movie->textures.data)[9] = EventData()->saved_textures[0];
    At<u32_be>(movie->textures.data)[8] = EventData()->saved_textures[1];
  }
  if (DeletesMovie(machine) != 0) {
    UiMoviesDelete(g, kEventMovie);
    MovieLoaded(machine) = 0;
  }
}

// TodaysEvent::Unloaded (sub_82259C48): its sound stopped, today's result
// shown again.
void EventUnloaded(Guest& g, ScreenMachine* machine, MessageDispatcher* dispatcher) {
  struct CueFrame {
    uint8_t linkage[80];
    u32_be cue;
    u32_be bank;
    u32_be stop_cue;
    u32_be stop_bank;
  };
  guest::StackFrame frame(g.ctx, 144);
  CueFrame* locals = At<CueFrame>(frame.Local(0));
  auto manager = [] { return At<u32_be>(*At<u32_be>(kSoundManager)); };
  locals->cue = kEventSoundCue;
  locals->bank = kEventSoundBank;
  const uint32_t playing = g.CallVirtual(manager(), AudioManagerSlots::kIsCuePlaying, &locals->bank, &locals->cue);
  if ((playing & 0xFF) != 0) {
    locals->stop_cue = kEventSoundCue;
    locals->stop_bank = kEventSoundBank;
    g.CallVirtual(manager(), AudioManagerSlots::kStopCue, &locals->stop_bank, &locals->stop_cue);
  }
  QueueMessage(dispatcher, kReenterResultMessage);
  machine->machine.state = kDormant;
}

// TodaysEvent::InitStates (sub_8225AA68)
constexpr Transition kEventTransitions[] = {
    {0, 1, 0x82259820, 0},        // Create
    {1, 1, 0x82259B00, 2},        // OpenMovie
    {2, 1, 0x82259B30, 0},        // WaitForMovie
    {4, 1, 0x8225A4C8, 5},        // Start
    {5, 1, 0x8225A460, 0},        // Draw
    {5, 0, 0x8225A920, 0},        // Update
    {10, 4, 0x82259D18, 0},       // Leave
    {5, 7, 0x82259BC8, 8},        // Unload
    {8, 3, 0x82259C48, 0},        // Unloaded
    {9, 8, 0x821BA140, 0},        // ScreenMachine::Reenter
    {5, 4, 0x82259D18, 0},        // Leave
    {9, 4, 0x82259D18, 0},        // Leave
    {7, 4, 0x82259948, 6},        // Destroy
};

constexpr uint32_t kEventPages = 0x8280F0DC;
constexpr uint32_t kEventMenu = 0x8280F0E0;

ScreenPages* EventPages() { return At<ScreenPages>(*At<u32_be>(kEventPages)); }

// The unlocks' images: the two assets of image i.
constexpr uint32_t kFirstImageAsset = 22695;
constexpr uint32_t kSecondImageAsset = 22740;
constexpr int32_t kImageCount = 46;
constexpr uint32_t kImageLoaded = 0x8218B708;  // Type2Hub::ImageLoaded

constexpr uint32_t kUnlockTitleString = 4651;
constexpr uint32_t kUnlockTextString = 6858;
constexpr int32_t kPlayMovie6 = 6;
constexpr uint32_t kType9ModeNext = 9;

// The event's messages to the type 9 mode.
constexpr uint32_t kEventDoneMessage = 7;

enum EventPage : int32_t { kUnlockPage = 0, kEndPage = 1 };
enum EventStep : int32_t {
  kEventIntroStep = 0,
  kEventFadeOutStep = 1,
  kNextUnlockStep = 2,
  kHubStep9 = 3,
  kNextPageStep = 4,
  kHubStep11 = 5,
};
// Type2Hub::Transition9 and Transition11, shared with the type 2 mode.
constexpr uint32_t kHubTransition9 = 0x8225A218;
constexpr uint32_t kHubTransition11 = 0x8225A2E8;

// A 56-byte data entry's fields the unlocks use.
int32_t NextPageOffset(const DataEntry56* entry) { return int32_t(entry->unknown_4[1]); }
uint32_t TitleString(const DataEntry56* entry) { return entry->unknown_4[2]; }
int32_t ImageIndex(const DataEntry56* entry) { return int32_t(entry->unknown_4[3]); }

const DataEntry56* DataEntry(Guest& g, uint32_t table, int32_t entry) {
  return At<DataEntry56>(g.Call(sub_821172F8, table, entry));  // DataTables::Entry56
}

void SetTextIn(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string,
               uint64_t argument = 0) {
  g.Call(sub_8211C3C8, movie, scene, node, string, argument, 0u, 0u, 0u);
}

// TodaysEvent::QueueEventMovies (sub_82259388): the career's movie (6 has 7
// after it), then the type 9 mode again.
void QueueEventMovies(Guest& g) {
  SaveData* save = SaveDataOf(0);
  BootMovies* list = At<BootMovies>(kBootMovies);
  for (u32_be& movie : list->movies) {
    movie = BootMovies::kEnd;
  }
  list->next_mode = kType9Mode;
  list->index = 0;
  list->skippable = 1;
  const int32_t queued = save->unknown_119900;
  list->movies[0] = queued;
  if (queued == kPlayMovie6) {
    list->movies[1] = 7;
  }
  save->unknown_119900 = kNoMovieQueued;
  list->next_mode = kType9ModeNext;
  g.Call(sub_82116418, save);
}

// TodaysEvent::Kind (sub_82259418): 0 nothing to show, 1 unlocks, 2 unlocks
// with movie 6 queued.
uint32_t EventKind() {
  const SaveData* save = SaveDataOf(0);
  if (save->unknown_117168 == 0) {
    return 0;
  }
  const int32_t queued = save->unknown_119900;
  if (queued >= 2 && queued <= 5) {
    return 1;
  }
  return queued == 6 ? 2 : 0;
}

u32_be* ImageBitWord(TodaysEventData* data, int32_t image) {
  return guest::Element<u32_be>(AddressOf(data->image_bits), uint32_t(image >> 5));
}

// TodaysEvent::MarkImages (sub_82259488): the images every page of every
// unlock shows.
void MarkImages(Guest& g) {
  SaveData* save = SaveDataOf(0);
  for (uint32_t i = 0; i < save->unknown_117168; i++) {
    const SaveUnlock& unlock = save->unlocks[i];
    int32_t entry = unlock.entry;
    const uint32_t table = unlock.table;
    while (true) {
      const DataEntry56* page = DataEntry(g, table, entry);
      const int32_t image = ImageIndex(page);
      if (image >= 0) {
        *ImageBitWord(EventData(), image) |= 1u << (image & 31);
      }
      if (NextPageOffset(page) == 0) {
        break;
      }
      entry += NextPageOffset(page);
    }
  }
}

enum NextEntry : uint32_t { kNextPage = 0, kNextUnlock = 1, kNoMoreUnlocks = 2 };

// TodaysEvent::NextUnlockEntry (sub_82259540): the shown unlock's next page,
// else the next unlock not shown yet; with none left the count is cleared.
uint32_t NextUnlockEntry(Guest& g) {
  if (EventData()->unlock.entry != -1) {
    const DataEntry56* page = DataEntry(g, EventData()->unlock.table, EventData()->unlock.entry);
    if (NextPageOffset(page) != 0) {
      EventData()->unlock.entry = EventData()->unlock.entry + NextPageOffset(page);
      return kNextPage;
    }
  }
  SaveData* save = SaveDataOf(0);
  for (uint32_t i = 0; i < save->unknown_117168; i++) {
    SaveUnlock& unlock = save->unlocks[i];
    if (unlock.shown == 0) {
      unlock.shown = 1;
      EventData()->unlock = unlock;
      return kNextUnlock;
    }
  }
  SaveDataOf(0)->unknown_117168 = 0;
  return kNoMoreUnlocks;
}

void FreeImageList(Guest& g, EventImageList& list) {
  while (list.count != 0) {
    list.count = list.count - 1;
    const uint32_t image = list.images[list.count];
    g.Call(sub_82259330, image);                  // Type2Hub::FreeImage
    g.Call(sub_82292D70, image, 0u, kMemRelease);  // VirtualFree
  }
}

// TodaysEvent::FreeImages (sub_82259630)
void FreeImages(Guest& g, TodaysEventData* data) {
  FreeImageList(g, data->first_images);
  FreeImageList(g, data->second_images);
}

// TodaysEvent::LoadImagePair (sub_822596E0): image i's two assets, each into
// a cleared buffer with its record listed.
void LoadImagePair(Guest& g, TodaysEventData* data, int32_t index) {
  struct Load {
    uint32_t asset;
    EventImageList* list;
  };
  const Load loads[] = {{kFirstImageAsset + uint32_t(index), &data->first_images},
                        {kSecondImageAsset + uint32_t(index), &data->second_images}};
  for (const Load& load : loads) {
    const uint32_t size = g.Call(sub_820A0860, load.asset);  // Archive::GetSize
    const uint32_t buffer = AllocPages(g, size);
    g.Call(sub_82293CF8, buffer, 0u, size);  // XMemSet
    EventImage* image = At<EventImage>(AllocPages(g, sizeof(EventImage)));
    image->index = uint32_t(index);
    image->loaded = 0;
    image->texture = 0;
    image->unknown_12 = 0;
    load.list->images[load.list->count] = AddressOf(image);
    load.list->count = load.list->count + 1;
    g.Call(sub_8209DF80, load.asset, buffer, kImageLoaded, image, 0u, 0u);  // Archive::Load
  }
}

// TodaysEvent::LoadImages (sub_822599D8)
void LoadImages(Guest& g) {
  for (int32_t i = 0; i < kImageCount; i++) {
    if ((*ImageBitWord(EventData(), i) & (1u << (i & 31))) != 0) {
      LoadImagePair(g, EventData(), i);
    }
  }
}

// TodaysEvent::Create (sub_82259820): the blocks; with unlocks to show their
// images marked and the movie loaded, else closed at once.
void CreateEvent(Guest& g, ScreenMachine* machine) {
  MovieLoaded(machine) = 0;
  NewPages(g, kEventPages);
  NewMenu(g, kEventMenu, 4);
  const uint32_t address = AllocPages(g, 68);
  *At<u32_be>(kEventData) = address;
  TodaysEventData* data = At<TodaysEventData>(address);
  data->unknown_0 = 0;
  data->unlock.entry = -1;
  data->first_images.count = 0;
  data->second_images.count = 0;
  data->image_bits[0] = 0;
  data->image_bits[1] = 0;
  if (EventKind() != 0) {
    MarkImages(g);
    machine->machine.state = WaitsForOpen(machine) != 0 ? kLoadMovie : kDormant;
  } else {
    MovieLoaded(machine) = 1;
    machine->machine.state = kDormant;
  }
}

// TodaysEvent::Destroy (sub_82259948): to the boot mode when a movie was
// queued; the images and blocks freed.
void DestroyEvent(Guest& g, ScreenMachine* machine) {
  if (EventData()->movie_queued != 0) {
    machine->machine.state = 20;
  }
  FreeImages(g, EventData());
  Free(g, kEventPages);
  Free(g, kEventMenu);
  Free(g, kEventData);
  *At<u32_be>(kEventPages) = 0;
  *At<u32_be>(kEventMenu) = 0;
  *At<u32_be>(kEventData) = 0;
}

// TodaysEvent::WaitForMovie (sub_82259B30): the movie and every image.
void WaitForEventMovie(ScreenMachine* machine) {
  if (MovieLoaded(machine) == 0 && UiMoviesIsLoaded(kEventMovie)) {
    TodaysEventData* data = EventData();
    if (ImagesLoaded(data->first_images) && ImagesLoaded(data->second_images)) {
      MovieLoaded(machine) = 1;
    }
  }
  if (MovieLoaded(machine) != 0) {
    machine->machine.state = WaitsForOpen(machine) != 0 ? kDormant : kOpen;
  }
}

// Movie 0's textures 9 and 8 given back.
void RestoreEventTextures(UiMovie* movie) {
  At<u32_be>(movie->textures.data)[9] = EventData()->saved_textures[0];
  At<u32_be>(movie->textures.data)[8] = EventData()->saved_textures[1];
}

// TodaysEvent::Leave (sub_82259D18)
void LeaveEvent(Guest& g, ScreenMachine* machine, MessageDispatcher* dispatcher) {
  machine->machine.state = kLeaving;
  UiMovie* movie = FindMovie(kEventMovie);
  if (AddressOf(movie) != 0) {
    UiMovieFinishAll(g, movie);
    RestoreEventTextures(movie);
  }
  UiMoviesDelete(g, kEventMovie);
  QueueMessage(dispatcher, kLeaveMessage);
}

// TodaysEvent::ShowImages (sub_8225A380): image i's two textures into the
// movie's textures 9 and 8 (0 where not loaded).
void ShowImages(uint32_t index) {
  UiMovie* movie = FindMovie(kEventMovie);
  auto texture = [&](const EventImageList& list) -> uint32_t {
    for (uint32_t i = 0; i < list.count; i++) {
      const EventImage* image = At<EventImage>(list.images[i]);
      if (image->index == index) {
        return image->texture;
      }
    }
    return 0;
  };
  At<u32_be>(movie->textures.data)[9] = texture(EventData()->first_images);
  At<u32_be>(movie->textures.data)[8] = texture(EventData()->second_images);
}

// Node (0, 0) shows while the text has more to reveal.
void ShowMoreMark(Guest& g, UiMovie* movie) {
  const bool more = g.Call(sub_8211DA98, movie, 0, 2) != 0;  // UiMovie::HasMoreText
  UiMovieFindNode(movie, 0, 0)->visible = more ? 1 : 0;
}

// TodaysEvent::ShowUnlock (sub_8225A588): the unlock's title, page text and
// images.
void ShowUnlock(Guest& g) {
  UiMovie* movie = FindMovie(kEventMovie);
  const DataEntry56* page = DataEntry(g, EventData()->unlock.table, EventData()->unlock.entry);
  SetTextIn(g, movie, 0, 1, TitleString(page) + kUnlockTitleString);
  SetTextIn(g, movie, 0, 2, uint32_t(int32_t(EventData()->unlock.entry)) + kUnlockTextString);
  ShowImages(uint32_t(ImageIndex(page)));
  ShowMoreMark(g, movie);
}

// TodaysEvent::SetUpTexts (sub_8225A018): the name, money, day and weekday.
void SetUpEventTexts(Guest& g) {
  UiMovie* movie = FindMovie(kEventMovie);
  SaveData* save = SaveDataOf(0);
  const int32_t day = save->day;
  g.Call(sub_8211DAF0, movie, 8, 6, &save->unknown_8);  // UiMovie::SetChildNameText
  g.Call(sub_8211C908, movie, 8, 9, uint32_t(save->unknown_6116));  // UiMovie::SetNumberText
  SetTextIn(g, movie, 8, 13, kNumberString, uint32_t(day > 999 ? 999 : day));
  SetPictureFrame(UiMovieFindNode(movie, 8, 11), uint32_t(day - day / 7 * 7));
  for (int32_t node : {6, 8, 7, 9}) {
    UiMovieFindNode(movie, 10, node)->visible = 0;
  }
  EventData()->unknown_0 = 1;
}

// TodaysEvent::EventPage (sub_82259DF8): accept reveals the rest of the text,
// then goes to the next page, the next unlock or the end.
void EventUnlockPage(Guest& g) {
  if (g.Call(sub_821843C8, uint32_t(*At<u32_be>(kEventMenu)), kMenuAccept) == 0) {  // MenuCursor::Pressed
    return;
  }
  g.Call(sub_82110318, kAcceptSound);  // MenuSound::Play
  UiMovie* movie = FindMovie(kEventMovie);
  if (g.Call(sub_8211DA40, movie, 0, 2) != 0) {  // UiMovie::RevealText
    ShowMoreMark(g, movie);
    return;
  }
  switch (NextUnlockEntry(g)) {
    case kNextPage:
      StartTransition(EventPages(), kHubStep11, kNextPageStep, kUnlockPage);
      break;
    case kNextUnlock:
      StartTransition(EventPages(), kHubStep9, kNextUnlockStep, kUnlockPage);
      break;
    case kNoMoreUnlocks:
      StartTransition(EventPages(), kEventFadeOutStep, -1, kEndPage);
      break;
  }
}

// TodaysEvent::EndPage (sub_82259F60): on to today's result, or with movie 6
// queued to the boot mode.
void EventEndPage(Guest& g, MessageDispatcher* dispatcher, ScreenMachine* machine) {
  if (EventKind() == 1) {
    QueueMessage(dispatcher, kEventDoneMessage);
    EventData()->movie_queued = 0;
  } else {
    machine->machine.state = kUnloaded;
    EventData()->movie_queued = 1;
    QueueEventMovies(g);
  }
}

// TodaysEvent::Draw (sub_8225A460)
void DrawEvent(Guest& g, ScreenMachine* machine, MessageDispatcher* dispatcher) {
  switch (EventPages()->page) {
    case kUnlockPage:
      EventUnlockPage(g);
      break;
    case kEndPage:
      EventEndPage(g, dispatcher, machine);
      break;
  }
}

// TodaysEvent::Start (sub_8225A4C8): its sound, the movie's textures kept,
// the texts, the first unlock and the intro.
void StartEvent(Guest& g) {
  {
    struct SoundFrame {
      uint8_t linkage[80];
      u32_be cue;
      u32_be bank;
    };
    guest::StackFrame frame(g.ctx, 112);
    SoundFrame* locals = At<SoundFrame>(frame.Local(0));
    locals->cue = kEventSoundCue;
    locals->bank = kEventSoundBank;
    g.Call(sub_82173710, &locals->bank, &locals->cue);  // Sound::Play
  }
  UiMovie* movie = FindMovie(kEventMovie);
  EventData()->saved_textures[0] = At<u32_be>(movie->textures.data)[9];
  EventData()->saved_textures[1] = At<u32_be>(movie->textures.data)[8];
  SetUpEventTexts(g);
  if (NextUnlockEntry(g) != kNoMoreUnlocks) {
    StartTransition(EventPages(), kEventIntroStep, -1, kUnlockPage);
  }
}

// TodaysEvent::Intro (sub_8225A650): the movie's animations and loops, the
// fade in, the first unlock; once done, scene 12's loop.
bool EventIntro(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kEventMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 2);
    PlayAnimation(g, movie, 8, 0);
    g.Call(sub_8211DFA8, movie);  // UiMovie::LoopLast
    PlayAnimation(g, movie, 15, 0);
    g.Call(sub_8211DFA8, movie);  // UiMovie::LoopLast
    g.Call(sub_8211DC88, movie, 2, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
    UiMovieMoveNamedAnimation(movie, 2, true);
    ScreenFadesFadeIn(FadePasses(kFadeInPasses), 0, 0, 0, 0);
    ShowUnlock(g);
    *started = 1;
  }
  const bool done = g.Call(sub_8211E378, movie, 0u) == 0;  // UiMovie::Run
  if (done) {
    PlayAnimation(g, movie, 12, 1);
    g.Call(sub_8211DF98, movie, 12, 1);  // UiMovie::Loop
  }
  return done;
}

// TodaysEvent::FadeOut (sub_8225A140): the loops finished, a 60-pass fade.
bool EventFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kEventMovie);
  if (*started == 0) {
    g.Call(sub_8211DFF8, movie, 8, 0);   // UiMovie::Finish
    g.Call(sub_8211DFF8, movie, 15, 0);  // UiMovie::Finish
    UiMovieFinishNamed(g, movie, 2);
    ScreenFadesFadeOut(60, 0, 0, 0, 0);
    *started = 1;
  }
  g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  return FadesDone();
}

// TodaysEvent::NextUnlock (sub_8225A7B8): a fade in on the next unlock.
bool EventNextUnlock(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kEventMovie);
  if (*started == 0) {
    ScreenFadesFadeIn(60, 0, 0, 0, 0);
    PlayAnimation(g, movie, -1, 4);
    ShowUnlock(g);
    *started = 1;
  }
  g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  return FadesDone();
}

// TodaysEvent::NextPage (sub_8225A888)
bool EventNextPage(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kEventMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 4);
    ShowUnlock(g);
    *started = 1;
  }
  return g.Call(sub_8211E378, movie, 0u) == 0;  // UiMovie::Run
}

// TodaysEvent::Update (sub_8225A920)
void UpdateEvent(Guest& g) {
  UiMovie* movie = FindMovie(kEventMovie);
  const bool stepped = StepPages(kEventPages, [&](int32_t step, u32_be* started) {
    switch (step) {
      case kEventIntroStep:
        return EventIntro(g, started);
      case kEventFadeOutStep:
        return EventFadeOut(g, started);
      case kNextUnlockStep:
        return EventNextUnlock(g, started);
      case kHubStep9:
        return g.CallAddress(kHubTransition9, started) != 0;
      case kNextPageStep:
        return EventNextPage(g, started);
      case kHubStep11:
        return g.CallAddress(kHubTransition11, started) != 0;
    }
    return false;  // Past the table (the original calls a word of its frame).
  });
  if (!stepped) {
    g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
  }
}

// ---- The type 9 mode

// The type 9 mode's block (Mode852::unknown_848, VirtualAlloc'd 19,300 bytes):
// its two screens' machines and which one shows.
struct ModeType9Block {
  static constexpr int32_t kResultScreen = 27;
  static constexpr int32_t kEventScreen = 0;

  ScreenMachine result;
  ScreenMachine event;
  i32_be shown;        // kResultScreen or kEventScreen.
  i32_be first_shown;
  uint8_t unknown_19288[12];
};
GUEST_OFFSET(ModeType9Block, event, 9640);
GUEST_OFFSET(ModeType9Block, shown, 19280);
GUEST_SIZE(ModeType9Block, 19300);

using ModeType9 = Mode852;

ModeType9Block* Block(ModeType9* mode) { return At<ModeType9Block>(mode->unknown_848); }

// The block's machine for a screen index (27 today's result, 0 today's
// event); nullptr for the others.
ScreenMachine* ScreenOf(ModeType9Block* block, int32_t index) {
  switch (index) {
    case ModeType9Block::kEventScreen:
      return &block->event;
    case ModeType9Block::kResultScreen:
      return &block->result;
  }
  return nullptr;
}

// The shown machine; with none, the words at guest 0 as the original reads.
ScreenMachine* ShownScreen(ModeType9Block* block) {
  ScreenMachine* machine = ScreenOf(block, block->shown);
  return machine != nullptr ? machine : reinterpret_cast<ScreenMachine*>(guest::Host(0));
}

// ModeType9::FindShown (sub_8225B170): the screen open or opening.
void FindShown(ModeType9Block* block) {
  for (int32_t i = 0; i < 47; i++) {
    ScreenMachine* machine = ScreenOf(block, i);
    if (machine != nullptr && (machine->machine.state == 5 || machine->machine.state == 4)) {
      block->shown = i;
    }
  }
}

// The mode's next-mode delegate set to one of its steps.
void SetModeStep(Mode* mode, uint32_t function) {
  mode->member_vtable = ModeDelegate::kVtable;
  mode->delegate_object = AddressOf(mode);
  mode->delegate_function = function;
  mode->delegate_adjustment = 0;
  mode->member = AddressOf(&mode->member_vtable);
}

constexpr uint32_t kNextModeStep = 0x8214F480;     // Mode::NextModeThunk
constexpr uint32_t kWaitForLoadsStep = 0x8222D718;
constexpr uint32_t kWaitForShownStep = 0x8223B7D0;
constexpr uint32_t kLeaveScreenStep = 0x8222D708;
constexpr uint32_t kLeavingStep = 0x8222D728;

constexpr uint32_t kStringTable = 0x826B5914;
constexpr uint32_t kType9Strings = 171;

// The mode's messages.
constexpr uint32_t kTickMessage = 0;
constexpr uint32_t kDrawMessage = 1;
constexpr uint32_t kCloseScreenMessage = 3;
constexpr uint32_t kOpenResultMessage = 6;
constexpr uint32_t kOpenEventMessage = 8;

void Dispatch(Guest& g, ModeType9* mode) {
  g.Call(sub_82106478, mode->mode.dispatcher());  // GameMessages::Dispatch
}

void ClearNext(NextMode* next) {
  next->mode = 0;
  next->change = 0;
}

// Both InitStates' functors in their 976-byte frames.
constexpr FunctorSlots kInitStatesSlots[] = {
    {484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548},
    {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};
constexpr uint32_t kInitStatesFrame = 976;

// TodaysResult::InitStates and TodaysEvent::InitStates (sub_82258CD0,
// sub_8225AA68).
void InitResultStates(Guest& g, ScreenMachine* machine) {
  static_assert(std::size(kResultTransitions) == std::size(kInitStatesSlots));
  AddTransitionsOnFrame(g, &machine->machine, AddressOf(machine), kResultTransitions,
                        kInitStatesSlots, std::size(kInitStatesSlots), kInitStatesFrame);
}
void InitEventStates(Guest& g, ScreenMachine* machine) {
  static_assert(std::size(kEventTransitions) == std::size(kInitStatesSlots));
  AddTransitionsOnFrame(g, &machine->machine, AddressOf(machine), kEventTransitions,
                        kInitStatesSlots, std::size(kInitStatesSlots), kInitStatesFrame);
}

// ModeType9::Init (sub_8225B1E8): the block and its two machines; today's
// event first when it has unlocks to show.
void InitMode(Guest& g, ModeType9* mode) {
  g.Call(sub_8211AED0, mode);  // Mode::StartScreen
  game::StringsLoad(g, At<game::StringTable>(uint32_t(*At<u32_be>(kStringTable))), kType9Strings);  // Strings::Load
  mode->unknown_848 = AllocPages(g, sizeof(ModeType9Block));
  {
    guest::StackFrame frame(g.ctx, 112);  // The game's frame, above the InitStates' records.
    InitResultStates(g, &Block(mode)->result);
    InitEventStates(g, &Block(mode)->event);
  }
  AddMessageHandler(mode->mode.dispatcher(), &Block(mode)->result.machine);
  AddMessageHandler(mode->mode.dispatcher(), &Block(mode)->event.machine);
  const int32_t first =
      EventKind() == 0 ? ModeType9Block::kResultScreen : ModeType9Block::kEventScreen;
  Block(mode)->first_shown = first;
  Block(mode)->shown = first;
  ModeType9Block* block = Block(mode);
  DeletesMovie(&block->result) = 0;
  WaitsForOpen(&block->result) = 1;
  WaitsForOpen(&block->event) = 1;
  DeletesMovie(&block->event) = 0;
  SetModeStep(&mode->mode, kWaitForLoadsStep);
  g.Call(sub_82245470, 1u, 0u, -1);  // LoadingScreen::Show
  ScreenFadesFadeIn(FadePasses(kFadeInPasses), 0, 0, 0, 0);
}

// ModeType9::IsLoaded (sub_8225B1C0): both movies loaded.
bool ModeLoaded(ModeType9* mode) {
  ModeType9Block* block = Block(mode);
  return MovieLoaded(&block->result) != 0 && MovieLoaded(&block->event) != 0;
}

// ModeType9::WaitForLoads (sub_8225B340): the loading screen until both
// movies are in, then the shown screen opened.
void WaitForLoads(Guest& g, NextMode* next, ModeType9* mode) {
  ClearNext(next);
  LoadingScreenRun(g, -1);
  if (ModeLoaded(mode)) {
    switch (Block(mode)->shown) {
      case ModeType9Block::kEventScreen:
        QueueMessage(mode->mode.dispatcher(), kOpenEventMessage);
        break;
      case ModeType9Block::kResultScreen:
        QueueMessage(mode->mode.dispatcher(), kOpenResultMessage);
        break;
    }
    SetModeStep(&mode->mode, kNextModeStep);
    LoadingScreenFinish(g, -1);
  }
  QueueMessage(mode->mode.dispatcher(), kDrawMessage);
  Dispatch(g, mode);
}

// ModeType9::WaitForShown (sub_8225B490): until the shown screen's movie is
// loaded again.
void WaitForShown(Guest& g, NextMode* next, ModeType9* mode) {
  ClearNext(next);
  FindShown(Block(mode));
  if (MovieLoaded(ShownScreen(Block(mode))) == 1) {
    SetModeStep(&mode->mode, kNextModeStep);
  }
  QueueMessage(mode->mode.dispatcher(), kDrawMessage);
  Dispatch(g, mode);
}

// ModeType9::LeaveScreen (sub_8225B598): the shown screen closed.
void LeaveScreen(Guest& g, NextMode* next, ModeType9* mode) {
  ClearNext(next);
  FindShown(Block(mode));
  QueueMessage(mode->mode.dispatcher(), kCloseScreenMessage);
  Dispatch(g, mode);
  SetModeStep(&mode->mode, kWaitForShownStep);
}

// ModeType9::NextMode (sub_8225B660): each tick the screens drawn and
// updated; the shown screen's state picks what comes next (8 its close,
// 10 leaving, 13 the garage, 20 the boot mode).
void NextModeTick(Guest& g, NextMode* next, ModeType9* mode) {
  guest::StackFrame frame(g.ctx, 144);  // The game's frame: the answer is built at +80.
  ClearNext(next);
  FindShown(Block(mode));
  if (ShownScreen(Block(mode))->machine.state == 8) {
    SetModeStep(&mode->mode, kLeaveScreenStep);
  }
  if (ShownScreen(Block(mode))->machine.state == 10) {
    QueueMessage(mode->mode.dispatcher(), kLeaveMessage);
  }
  QueueMessage(mode->mode.dispatcher(), kDrawMessage);
  QueueMessage(mode->mode.dispatcher(), kTickMessage);
  Dispatch(g, mode);
  const uint32_t state = ShownScreen(Block(mode))->machine.state;
  if (state == 13 || state == 20) {
    // Built in the frame and copied whole: bytes 1 to 3 as the stack held them.
    NextMode* answer = At<NextMode>(frame.Local(80));
    answer->mode = state == 13 ? ModeTypes::kGarage : ModeTypes::kBoot;
    answer->change = 1;
    std::memcpy(next, answer, sizeof(NextMode));
  }
}

// ModeType9::Leaving (sub_8225B8A0): both screens told to leave; once each
// has gone (states 6, 12, 13, 14 or 20) the mode's last step.
void Leaving(Guest& g, NextMode* next, ModeType9* mode) {
  ClearNext(next);
  QueueMessage(mode->mode.dispatcher(), kLeaveMessage);
  Dispatch(g, mode);
  ModeType9Block* block = Block(mode);
  for (int32_t i = 0; i < 47; i++) {
    ScreenMachine* machine = ScreenOf(block, i);
    if (machine == nullptr) {
      continue;
    }
    switch (uint32_t(machine->machine.state)) {
      case 6:
      case 12:
      case 13:
      case 14:
      case 20:
        break;
      default:
        return;
    }
  }
  SetModeStep(&mode->mode, kLeavingStep);
}

}  // namespace
}  // namespace game

using namespace game;

#define SBX_RACE_RESULTS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// The machine's handlers: r3 the machine, r4 the mode's dispatcher.

// TodaysResult::OpenMovie: UiMovies::Open's answer in r3.
extern "C" REX_FUNC(sub_82257E88) {
  SBX_RACE_RESULTS_FALLBACK(sub_82257E88)
  ctx.r3.u64 = g.Call(sub_8211E9C8, uint32_t(kResultMovie), kResultAsset);  // UiMovies::Open
}

// TodaysResult::ReadDay
extern "C" REX_FUNC(sub_82257E98) {
  SBX_RACE_RESULTS_FALLBACK(sub_82257E98)
  ReadDay(g);
}

// TodaysResult::QueueMovie
extern "C" REX_FUNC(sub_82258098) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258098)
  QueueCareerMovie(g);
}

// TodaysResult::Create
extern "C" REX_FUNC(sub_82258118) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258118)
  CreateResult(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysResult::Destroy
extern "C" REX_FUNC(sub_82258220) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258220)
  DestroyResult(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysResult::WaitForMovie
extern "C" REX_FUNC(sub_822582A8) {
  SBX_RACE_RESULTS_FALLBACK(sub_822582A8)
  WaitForResultMovie(At<ScreenMachine>(ctx.r3.u32));
}

// TodaysResult::Unloaded
extern "C" REX_FUNC(sub_82258318) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258318)
  At<ScreenMachine>(ctx.r3.u32)->machine.state = kUnloaded;
}

// TodaysResult::WaitPage
extern "C" REX_FUNC(sub_82258328) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258328)
  ResultWaitPage(g);
}

// TodaysResult::Unload
extern "C" REX_FUNC(sub_82258398) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258398)
  UnloadResult(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysResult::Leave
extern "C" REX_FUNC(sub_82258400) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258400)
  LeaveResult(g, At<ScreenMachine>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// TodaysResult::LeavePage: r3 the mode's dispatcher.
extern "C" REX_FUNC(sub_822584A8) {
  SBX_RACE_RESULTS_FALLBACK(sub_822584A8)
  ResultLeavePage(g, At<MessageDispatcher>(ctx.r3.u32));
}

// The steps: r3 the started word; 1 when done.
extern "C" REX_FUNC(sub_82258550) {  // TodaysResult::Intro
  SBX_RACE_RESULTS_FALLBACK(sub_82258550)
  ctx.r3.u64 = ResultIntro(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82258600) {  // TodaysResult::ShowLoop
  SBX_RACE_RESULTS_FALLBACK(sub_82258600)
  ctx.r3.u64 = ResultShowLoop(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82258698) {  // TodaysResult::FadeOut
  SBX_RACE_RESULTS_FALLBACK(sub_82258698)
  ctx.r3.u64 = ResultFadeOut(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// TodaysResult::SetTexts
extern "C" REX_FUNC(sub_82258758) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258758)
  SetResultTexts(g);
}

// TodaysResult::Draw
extern "C" REX_FUNC(sub_82258A40) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258A40)
  DrawResult(g, At<MessageDispatcher>(ctx.r4.u32));
}

// TodaysResult::Update
extern "C" REX_FUNC(sub_82258AA0) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258AA0)
  UpdateResult(g);
}

// TodaysResult::SetUpMovie
extern "C" REX_FUNC(sub_82258BD0) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258BD0)
  SetUpResultMovie(g);
}

// TodaysResult::Start
extern "C" REX_FUNC(sub_82258C78) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258C78)
  StartResult(g);
}

// TodaysResult::InitStates: r3 the machine.
extern "C" REX_FUNC(sub_82258CD0) {
  SBX_RACE_RESULTS_FALLBACK(sub_82258CD0)
  InitResultStates(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::OpenMovie: the movie, then its images (TodaysEvent::LoadImages).
extern "C" REX_FUNC(sub_82259B00) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259B00)
  g.Call(sub_8211E9C8, uint32_t(kEventMovie), kEventAsset);  // UiMovies::Open
  g.Call(sub_822599D8);  // TodaysEvent::LoadImages
}

// TodaysEvent::ImagesLoadedA and B: r3 the data. 1 when every image is in.
extern "C" REX_FUNC(sub_82259A70) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259A70)
  ctx.r3.u64 = ImagesLoaded(At<TodaysEventData>(ctx.r3.u32)->first_images) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82259AB8) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259AB8)
  ctx.r3.u64 = ImagesLoaded(At<TodaysEventData>(ctx.r3.u32)->second_images) ? 1 : 0;
}

// TodaysEvent::Unload
extern "C" REX_FUNC(sub_82259BC8) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259BC8)
  UnloadEvent(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::Unloaded
extern "C" REX_FUNC(sub_82259C48) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259C48)
  EventUnloaded(g, At<ScreenMachine>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// TodaysEvent::InitStates: r3 the machine.
extern "C" REX_FUNC(sub_8225AA68) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225AA68)
  InitEventStates(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::QueueEventMovies
extern "C" REX_FUNC(sub_82259388) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259388)
  QueueEventMovies(g);
}

// TodaysEvent::Kind
extern "C" REX_FUNC(sub_82259418) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259418)
  ctx.r3.u64 = EventKind();
}

// TodaysEvent::MarkImages
extern "C" REX_FUNC(sub_82259488) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259488)
  MarkImages(g);
}

// TodaysEvent::NextUnlockEntry: 0 the next page, 1 the next unlock, 2 none.
extern "C" REX_FUNC(sub_82259540) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259540)
  ctx.r3.u64 = NextUnlockEntry(g);
}

// TodaysEvent::FreeImages: r3 the data.
extern "C" REX_FUNC(sub_82259630) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259630)
  FreeImages(g, At<TodaysEventData>(ctx.r3.u32));
}

// TodaysEvent::LoadImagePair: r3 the data, r4 the image.
extern "C" REX_FUNC(sub_822596E0) {
  SBX_RACE_RESULTS_FALLBACK(sub_822596E0)
  LoadImagePair(g, At<TodaysEventData>(ctx.r3.u32), ctx.r4.s32);
}

// TodaysEvent::Create
extern "C" REX_FUNC(sub_82259820) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259820)
  CreateEvent(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::Destroy
extern "C" REX_FUNC(sub_82259948) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259948)
  DestroyEvent(g, At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::LoadImages
extern "C" REX_FUNC(sub_822599D8) {
  SBX_RACE_RESULTS_FALLBACK(sub_822599D8)
  LoadImages(g);
}

// TodaysEvent::WaitForMovie
extern "C" REX_FUNC(sub_82259B30) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259B30)
  WaitForEventMovie(At<ScreenMachine>(ctx.r3.u32));
}

// TodaysEvent::Leave
extern "C" REX_FUNC(sub_82259D18) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259D18)
  LeaveEvent(g, At<ScreenMachine>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// TodaysEvent::EventPage
extern "C" REX_FUNC(sub_82259DF8) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259DF8)
  EventUnlockPage(g);
}

// TodaysEvent::EndPage: r3 the dispatcher, r4 the machine.
extern "C" REX_FUNC(sub_82259F60) {
  SBX_RACE_RESULTS_FALLBACK(sub_82259F60)
  EventEndPage(g, At<MessageDispatcher>(ctx.r3.u32), At<ScreenMachine>(ctx.r4.u32));
}

// TodaysEvent::SetUpTexts
extern "C" REX_FUNC(sub_8225A018) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A018)
  SetUpEventTexts(g);
}

// The steps: r3 the started word; 1 when done.
extern "C" REX_FUNC(sub_8225A140) {  // TodaysEvent::FadeOut
  SBX_RACE_RESULTS_FALLBACK(sub_8225A140)
  ctx.r3.u64 = EventFadeOut(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// TodaysEvent::ShowImages: r3 the image.
extern "C" REX_FUNC(sub_8225A380) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A380)
  ShowImages(ctx.r3.u32);
}

// TodaysEvent::Draw
extern "C" REX_FUNC(sub_8225A460) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A460)
  DrawEvent(g, At<ScreenMachine>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// TodaysEvent::Start
extern "C" REX_FUNC(sub_8225A4C8) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A4C8)
  StartEvent(g);
}

// TodaysEvent::ShowUnlock
extern "C" REX_FUNC(sub_8225A588) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A588)
  ShowUnlock(g);
}

extern "C" REX_FUNC(sub_8225A650) {  // TodaysEvent::Intro
  SBX_RACE_RESULTS_FALLBACK(sub_8225A650)
  ctx.r3.u64 = EventIntro(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8225A7B8) {  // TodaysEvent::NextUnlock
  SBX_RACE_RESULTS_FALLBACK(sub_8225A7B8)
  ctx.r3.u64 = EventNextUnlock(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8225A888) {  // TodaysEvent::NextPage
  SBX_RACE_RESULTS_FALLBACK(sub_8225A888)
  ctx.r3.u64 = EventNextPage(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// TodaysEvent::Update
extern "C" REX_FUNC(sub_8225A920) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225A920)
  UpdateEvent(g);
}

// ModeType9::FindShown: r3 the block.
extern "C" REX_FUNC(sub_8225B170) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225B170)
  FindShown(At<ModeType9Block>(ctx.r3.u32));
}

// ModeType9::IsLoaded: r3 the mode's +32 interface.
extern "C" REX_FUNC(sub_8225B1C0) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225B1C0)
  ctx.r3.u64 = ModeLoaded(At<ModeType9>(ctx.r3.u32 - 32)) ? 1 : 0;
}

// ModeType9::Init: r3 the mode.
extern "C" REX_FUNC(sub_8225B1E8) {
  SBX_RACE_RESULTS_FALLBACK(sub_8225B1E8)
  InitMode(g, At<ModeType9>(ctx.r3.u32));
}

// The mode's steps: r3 the answer (a NextMode), r4 the mode; r3 returned.
#define SBX_MODE_STEP(address, step)                                \
  extern "C" REX_FUNC(sub_##address) {                              \
    SBX_RACE_RESULTS_FALLBACK(sub_##address)                        \
    const uint32_t answer = ctx.r3.u32;                             \
    step(g, At<NextMode>(answer), At<ModeType9>(ctx.r4.u32));       \
    ctx.r3.u64 = answer;                                            \
  }

SBX_MODE_STEP(8225B340, WaitForLoads)  // ModeType9::WaitForLoads
SBX_MODE_STEP(8225B490, WaitForShown)  // ModeType9::WaitForShown
SBX_MODE_STEP(8225B598, LeaveScreen)   // ModeType9::LeaveScreen
SBX_MODE_STEP(8225B660, NextModeTick)  // ModeType9::NextMode
SBX_MODE_STEP(8225B8A0, Leaving)       // ModeType9::Leaving

#undef SBX_MODE_STEP
