// The kind 6 race's results menu (Kind6Menu, --native_kind6_menu): the
// time's online ranking (Xbox Live: the stats upload and the board around
// the player), saving the replay, and quitting. Its main pages run the menu
// and its steps; its dialog pages a question, a message or a wait beside
// them. The stats calls themselves are still recompiled.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/save_interface.h"
#include "game/type12_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

SBX_SETTING_BOOL(native_kind6_menu, true, "Overrides", "Race",
                 "The kind 6 race's results menu (online ranking, replay saving).");

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_kind6_menu); }

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

Kind6Menu* Menu() { return At<Kind6Menu>(Global(kKind6MenuBlock)); }
OnlineMatch* Request() { return At<OnlineMatch>(Global(kSystemRequest)); }
UiMovie* MovieOf(const u32_be& movie) { return MovieAt(movie); }
UiMovie* MainMovie() { return MovieOf(Menu()->main_movie); }

// The menu's modes: 0 to 2 online (the ranking), others offline.
bool Online(uint32_t mode) { return mode == 0 || mode == 1 || mode == 2; }

// The replay slots' list ([0x8280F1F8]): 36-byte entries.
struct ReplaySlots {
  uint8_t unknown_0[12];
  u32_be entries;
  uint8_t unknown_16[4];
  i32_be count;
};
constexpr uint32_t kReplaySlots = 0x8280F1F8;
struct ReplaySlot {
  u16_be date[6];  // Year, month, day of week (unused), day, hour, minute.
  uint8_t unknown_12[4];
  u32_be time;  // As Kind6Record::time.
  u32_be kind;  // 0 to 3.
  u32_be car;
  i32_be number;  // The slot's number (0 an empty slot).
  u32_be item;    // The course or event (by kind).
};
GUEST_SIZE(ReplaySlot, 36);
GUEST_OFFSET(ReplaySlot, time, 16);
GUEST_OFFSET(ReplaySlot, number, 28);
ReplaySlots* Slots() { return At<ReplaySlots>(Global(kReplaySlots)); }

// The race's course (0 to 7) and its night flag.
constexpr uint32_t kRaceCourse = 0x8280F660;
constexpr uint32_t kRaceAtNight = 0x8280F680;
// The main rows' help texts (char strings; writable).
constexpr uint32_t kRowHelp = 0x82626400;
// .rdata
constexpr uint32_t kHelpScrollSpeed = 0x82000A20;  // 1.0

// Stats request kinds (Xbox Live: XUserReadStats and the upload).
constexpr uint32_t kRequestUpload = 4109;
constexpr uint32_t kRequestRanked = 4111;
constexpr uint32_t kRequestRead = 4112;

constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundMoved = 4;
constexpr uint32_t kSoundOpen = 5;

// The main pages (Update's table) and steps (Draw's).
enum MainPage : int32_t {
  kMainPage = 0,
  kAnswerPage = 1,
  kSlotPage = 2,
  kSavePage = 3,
  kOverwritePage = 4,
  kSavingPage = 5,
  kRankedPage = 6,
  kRankingReadPage = 7,
  kUploadWaitPage = 8,
  kRankingShownPage = 9,
  kUploadResultPage = 10,
  kIdlePage = 11,
  kRankingPage = 12,
  kQuitPage = 13,
  kMessageBackPage = 14,
};
enum MainStep : int32_t {
  kIntroStep = 0,
  kShowStep = 1,
  kRunToEndStep = 2,
  kMoveStep = 3,
  kOpenListStep = 4,
  kCloseListStep = 5,
  kMoveListStep = 6,
  kBackToQuitStep = 7,
};
// The dialog pages and steps.
enum DialogPage : int32_t {
  kNoDialogPage = 0,
  kQuestionPage = 1,
  kQuestionAnswerPage = 2,
  kMessagePage = 3,
  kWaitingPage = 4,
  kIdleDialogPage = 5,
};
enum DialogStep : int32_t {
  kOpenQuestionStep = 0,
  kCloseQuestionStep = 1,
  kOpenMessageStep = 2,
  kCloseMessageStep = 3,
  kMoveQuestionStep = 4,
  kOpenWaitingStep = 5,
  kCloseWaitingStep = 6,
};

// The dialogs (Kind6Menu::dialog).
constexpr uint32_t kDialogQuestion = 0;
constexpr uint32_t kDialogMessage = 1;
constexpr uint32_t kDialogWaiting = 2;
constexpr uint32_t kNoDialog = 3;

void Go(ScreenPages* pages, int32_t page, int32_t step, int32_t after) {
  ScreenPagesGo(pages, page, step, after);
}
void GoMain(int32_t page, int32_t step = kNoPage, int32_t after = kNoPage) {
  Go(&Menu()->pages, page, step, after);
}
void GoDialog(int32_t page, int32_t step = kNoPage, int32_t after = kNoPage) {
  Go(&Menu()->dialog_pages, page, step, after);
}

void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  g.Call(sub_8211ADD0, movie, scene, node);  // UiMovie::ShowNode
}
void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  g.Call(sub_8211AE18, movie, scene, node);  // UiMovie::HideNode
}
// UiMovie::SetNodeText with up to three of the string's arguments.
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  g.Call(sub_8211C9B0, movie, node, string);
}
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t a) {
  g.Call(sub_8211C9B0, movie, node, string, a);
}
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t a,
                 uint32_t b, uint32_t c) {
  g.Call(sub_8211C9B0, movie, node, string, a, b, c);
}
MovieNode* ChildOf(MovieNode* node, uint32_t index) {
  return Child(reinterpret_cast<MovieGroup*>(node), index);
}
MoviePicture* PictureOf(MovieNode* node) { return reinterpret_cast<MoviePicture*>(node); }

// UiMovie::SetCharText (sub_8211C498) and RestartTextScroll on scene 2's help
// line: the main row's help.
void ShowRowHelp(Guest& g, UiMovie* movie) {
  const uint32_t text = *At<u32_be>(kRowHelp + 4 * uint32_t(int32_t(Menu()->cursor.row)));
  g.Call(sub_8211C498, movie, 2, 0u, text);
  g.Call(sub_8211C7C8, movie, 2, 0u);  // UiMovie::RestartTextScroll
}

// Xbox Live: the board read's own row.
uint32_t PlayerPosition() { return uint32_t(game::LeaderboardRank()); }

// The rank read's rows ([0x826B65A0], the LeaderboardRead), none read: -1
// rows.
const LeaderboardResults* RankReadOf() { return At<LeaderboardRead>(Global(kRankRead))->results; }
const LeaderboardRow* RankRowOf(uint32_t index) {
  return guest::Element<LeaderboardRow>(RankReadOf()->rows.address, index);
}

}  // namespace

// ---- Helpers

// Kind6Menu::SetCursorX (sub_8221B4E0): the main rows' highlight at `y`.
void Kind6MenuPlaceHighlight(uint32_t y) {
  const float position = float(y);
  UiMovieFindNode(MainMovie(), 3, 0)->y = position;
}

// Kind6Menu::HidePanels (sub_8221AD08): scene 1's panels 4 to 9.
void Kind6MenuHidePanels(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  UiMovie* movie = MainMovie();
  for (int32_t node = 4; node <= 9; node++) {
    HideNode(g, movie, 1, node);
  }
}

// Kind6Menu::ShowPanelA (sub_8221AD98): panels 4 and 5 (picture 0), the rest
// hidden.
void Kind6MenuShowPanelA(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MainMovie();
  ShowNode(g, movie, 1, 4);
  ShowNode(g, movie, 1, 5);
  MovieNode* left = UiMovieFindNode(movie, 1, 4);
  MovieNode* right = UiMovieFindNode(movie, 1, 5);
  if (left == nullptr || right == nullptr) {
    return;
  }
  PictureOf(left)->texture_entry = 0;
  PictureOf(right)->texture_entry = 0;
  for (int32_t node = 6; node <= 9; node++) {
    HideNode(g, movie, 1, node);
  }
}

// Kind6Menu::ShowPanelB (sub_8221ABE8): panels 4 and 5 (picture 0) and 6
// and 7 (picture 1); 8 and 9 hidden.
void Kind6MenuShowPanelB(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MainMovie();
  ShowNode(g, movie, 1, 4);
  ShowNode(g, movie, 1, 5);
  MovieNode* first = UiMovieFindNode(movie, 1, 4);
  MovieNode* second = UiMovieFindNode(movie, 1, 5);
  if (first == nullptr || second == nullptr) {
    return;
  }
  PictureOf(first)->texture_entry = 0;
  PictureOf(second)->texture_entry = 0;
  ShowNode(g, movie, 1, 6);
  ShowNode(g, movie, 1, 7);
  first = UiMovieFindNode(movie, 1, 6);
  second = UiMovieFindNode(movie, 1, 7);
  if (first == nullptr || second == nullptr) {
    return;
  }
  PictureOf(first)->texture_entry = 1;
  PictureOf(second)->texture_entry = 1;
  HideNode(g, movie, 1, 8);
  HideNode(g, movie, 1, 9);
}

// Kind6Menu::ShowHelp (sub_8221AE78): the first row's help, scrolling.
void Kind6MenuShowHelp(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  UiMovie* movie = MainMovie();
  g.Call(sub_8211C498, movie, 2, 0u, uint32_t(Global(kRowHelp)));  // UiMovie::SetCharText
  g.ctx.f1.f64 = double(*At<guest::f32_be>(kHelpScrollSpeed));
  g.Call(sub_8211C6C0, movie, 2, 0u, 300u);  // UiMovie::SetScrollSpeed (f1 the speed)
  g.Call(sub_8211C740, movie, 2, 0u, 1u);    // UiMovie::ScrollText
}

// Kind6Menu::ShowCourse (sub_8221AEF0): scene 9's labels, the course's map
// pictures (and the second for courses 4 and 5), and its named animation.
void Kind6MenuShowCourse(Guest& g) {
  guest::StackFrame frame(g.ctx, 240);
  UiMovie* movie = MainMovie();
  SetSceneText(g, movie, 9, 55, 403);
  SetSceneText(g, movie, 9, 56, 402);
  SetSceneText(g, movie, 9, 57, 408);
  SetSceneText(g, movie, 9, 58, 409);
  static constexpr int32_t kMaps[8] = {0, 0, 2, 2, 5, 6, 3, 4};
  static constexpr int32_t kSecondMaps[8] = {-1, -1, -1, -1, 25, 26, -1, -1};
  static constexpr int32_t kAnimations[8] = {1, 0, 2, 3, 4, 5, 6, 7};
  const uint32_t course = Global(kRaceCourse);
  const uint32_t index = course <= 7 ? course : 0;
  for (int32_t i = 0; i < 27; i++) {
    UiMovieFindNode(movie, 9, i + 6)->visible = 0;
  }
  UiMovieFindNode(movie, 9, kMaps[index] + 6)->visible = 1;
  UiMovieFindNode(movie, 9, kSecondMaps[index] + 6)->visible = 1;
  for (int32_t i = 0; i < 19; i++) {
    FinishNamed(g, movie, i + 47);
  }
  const int32_t named = kAnimations[index] + 47;
  FinishNamed(g, movie, named);
  PlayNamed(g, movie, named);
}

// Kind6Menu::ShowReplay (sub_8221A920): a replay slot's details on scene 14
// (its date, kind, car, time, item and number), or cleared for none or an
// empty slot. The date's fifth word goes on the original's frame as the
// text's stack argument.
void Kind6MenuShowReplay(Guest& g, const ReplaySlot* slot) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = MainMovie();
  if (slot == nullptr || slot->number == 0) {
    UiMovieFindNode(movie, 14, 0)->visible = 0;
    for (uint32_t child : {9u, 10u, 19u, 20u, 21u, 12u, 13u}) {
      g.Call(sub_8211C640, movie, 14, child);  // UiMovie::ClearText
    }
    return;
  }
  *At<u32_be>(frame.Local(84)) = uint32_t(slot->date[5]);
  g.Call(sub_8211C3C8, movie, 14, 9u, 531u, uint32_t(slot->date[0]), uint32_t(slot->date[1]),
         uint32_t(slot->date[3]), uint32_t(slot->date[4]));  // UiMovie::SetText
  SetSceneText(g, movie, 14, 10, uint32_t(slot->kind) + 474);
  SetSceneText(g, movie, 14, 19, uint32_t(slot->car) + 1647);
  SetSceneText(g, movie, 14, 20, uint32_t(slot->car) + 1791);
  SetSceneText(g, movie, 14, 21, uint32_t(slot->car) + 1719);
  const uint32_t time = slot->time;
  g.Call(sub_8211C3C8, movie, 14, 13u, 529u, (time >> 16) & 0x7FFF, (time >> 10) & 63,
         time & 1023);  // UiMovie::SetText
  uint32_t item_text = 0;
  bool has_item = true;
  switch (uint32_t(slot->kind)) {
    case 0:
      PictureOf(UiMovieFindNode(movie, 14, 17))->texture_entry = 0;
      item_text = uint32_t(slot->item) + 4651;
      break;
    case 1:
    case 3: {
      // The events' names, listed on the frame and indexed unchecked.
      static constexpr uint32_t kEvents[8] = {396, 397, 398, 399, 402, 403, 405, 404};
      u32_be* events = At<u32_be>(frame.Local(96));
      for (int i = 0; i < 8; i++) {
        events[i] = kEvents[i];
      }
      PictureOf(UiMovieFindNode(movie, 14, 17))->texture_entry = 1;
      item_text = *At<u32_be>(frame.Local(96) + 4 * uint32_t(slot->item));
      break;
    }
    case 2:
      PictureOf(UiMovieFindNode(movie, 14, 17))->texture_entry = 0;
      item_text = 478;
      break;
    default:
      has_item = false;
      break;
  }
  if (has_item) {
    SetSceneText(g, movie, 14, 12, item_text);
  }
  UiMovieFindNode(movie, 14, 0)->visible = 1;
  MovieNode* tens = UiMovieFindNode(movie, 14, 5);
  MovieNode* ones = UiMovieFindNode(movie, 14, 6);
  const int32_t number = slot->number;
  PictureOf(tens)->texture_entry = uint32_t(number >= 10 ? number / 10 : 0);
  PictureOf(ones)->texture_entry = uint32_t(number % 10);
}

// Kind6Menu::ShowTimeOnly (sub_8221B118): the time's line without the board:
// the five rows' labels.
void Kind6MenuShowTimeOnly(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MainMovie();
  if (Menu()->ranking_shown != 0) {
    HideNode(g, movie, -1, 16);
  }
  ShowNode(g, movie, -1, 17);
  SetSceneText(g, movie, -1, 17, 532);
  for (int32_t i = 0; i < 5; i++) {
    MovieNode* row = UiMovieFindNode(movie, -1, 23 + i);
    row->visible = 1;
    SetNodeText(g, movie, ChildOf(row, 0), 534);
    SetNodeText(g, movie, ChildOf(row, 1), 535);
    PictureOf(ChildOf(ChildOf(row, 2), 0))->texture_entry = 0;
    SetNodeText(g, movie, ChildOf(row, 6), 532);
  }
}

// Kind6Menu::ShowList (sub_8221B218): the replay list's nine rows from the
// first shown (472 a used slot with its number, 473 empty) and its arrows.
void Kind6MenuShowList(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  const ReplaySlots* slots = Slots();
  const int32_t count = slots->count;
  const uint32_t entries = slots->entries;
  UiMovie* movie = MainMovie();
  const int32_t first = int32_t(Menu()->replay_list.unknown_4[0]);
  const int32_t shown = count < 9 ? count : 9;
  MovieNode* group = UiMovieFindNode(movie, 14, 2);
  for (uint32_t i = 0; i < 9; i++) {
    g.Call(sub_8211CE18, movie, ChildOf(group, i + 5));  // UiMovie::ClearNodeText
  }
  for (int32_t i = 0; i < shown; i++) {
    const ReplaySlot* slot = guest::Element<ReplaySlot>(entries, uint32_t(first + i));
    const int32_t number = slot->number;
    SetNodeText(g, movie, ChildOf(group, uint32_t(i + 5)), number == 0 ? 473 : 472, uint32_t(number));
  }
  uint32_t up = 1;
  uint32_t down = 1;
  if (count <= 9) {
    up = 0;
    down = 0;
  } else if (first == 0) {
    up = 0;
  } else if (first == count - 9) {
    down = 0;
  }
  UiMovieFindNode(movie, 14, 7)->visible = up;
  UiMovieFindNode(movie, 14, 8)->visible = down;
}

// Kind6Menu::SaveReplay (sub_8221B3A8): the replay's record built on the
// original's frame (the date now, the race's word +60, its car's ranking
// word, the race kind and its course or event) and the save asked for the
// picked slot (RaceDialog::AskSlot).
void Kind6MenuSaveReplay(Guest& g) {
  guest::StackFrame frame(g.ctx, 176);
  constexpr uint32_t kRaceData = 0x826B580C;
  constexpr uint32_t kReplayBuffer = 0x826B5830;
  constexpr uint32_t kStages = 0x6CE68;        // The race data's stages.
  constexpr uint32_t kRaceKind = 0xCA1F0;      // The race data's kind word.
  constexpr uint32_t kRecord = 80;
  const uint32_t race = Global(kRaceData);
  const uint32_t selection = Menu()->replay_list.selection;
  const uint32_t stages = race + kStages;
  const uint32_t slot = uint32_t(Menu()->replay_list.unknown_4[0]) + selection;
  const auto stage = [&] { return g.Call(sub_820FFFA8, stages, -1); };  // Stages::Get
  stage();
  u32_be* record = At<u32_be>(frame.Local(kRecord));
  for (int i = 0; i < 9; i++) {
    record[i] = 0;
  }
  const uint32_t replay = Global(kReplayBuffer);
  g.Call(sub_82294300, frame.Local(kRecord));  // The system time into the record's date
  record[6] = *At<u32_be>(race + 60);
  record[4] = g.Call(sub_821018B0, uint32_t(*At<u32_be>(stage() + 3932)));
  switch (int32_t(*At<u32_be>(race + kRaceKind))) {
    case 1:
      record[8] = *At<u32_be>(stage() + 980);
      record[5] = 0;
      break;
    case 2:
      record[8] = *At<u32_be>(stage() + 3892);
      record[5] = 1;
      break;
    case 4:
      record[8] = 0;
      record[5] = 2;
      break;
    case 6:
      record[8] = *At<u32_be>(stage() + 3892);
      record[5] = 3;
      break;
    default:
      break;
  }
  RaceDialogAskSlot(g, slot, frame.Local(kRecord), replay);
}

// Kind6Menu::RankingTime (sub_8221B538): a board row's time (ms, the rank
// read's +44's +16) as minutes, seconds and thousandths, at most 59:59.999.
void Kind6MenuRankingTime(uint32_t index, u32_be* minutes, u32_be* seconds, u32_be* thousandths) {
  uint64_t ms = 0;
  if (Global(kRankRead) != 0) {
    ms = RankRowOf(index)->columns->column[0].value;
  }
  const uint64_t total_seconds = ms / 1000;
  *thousandths = uint32_t(ms - total_seconds * 1000);
  const uint64_t minute_count = total_seconds / 60;
  *seconds = uint32_t(total_seconds - minute_count * 60);
  *minutes = uint32_t(minute_count);
  if (uint32_t(minute_count) >= 60) {
    *minutes = 59;
    *seconds = 59;
    *thousandths = 999;
  }
}

// Kind6Menu::ShowRanking (sub_8221BFB8): the time's line and the board's
// rows around the player (up to five, from two above; the first rows left
// empty when the player is near the top): rank, name, car logo and time.
void Kind6MenuShowRanking(Guest& g) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = MainMovie();
  const int32_t position = int32_t(PlayerPosition());
  const auto board_start = [] {
    return Global(kRankRead) != 0 ? int32_t(RankReadOf()->total) : -1;
  };
  const int32_t start = board_start();
  int32_t entry = position >= 2 ? position - 2 : 0;
  uint32_t first_row = 0;
  if (start >= 5) {
    first_row = 0;
  } else if (start == 1) {
    first_row = 2;
  } else if (start == 2) {
    first_row = (position == 0 ? 1 : 0) + 1;
  } else if (start == 3 || start == 4) {
    first_row = position == 0 ? 2 : (position - 1 == 0 ? 1 : 0);
  } else {
    return;
  }
  if (Menu()->ranking_shown != 0) {
    ShowNode(g, movie, -1, 16);
  }
  ShowNode(g, movie, -1, 17);
  const uint32_t time = Menu()->record.time;
  g.Call(sub_8211C3C8, movie, -1, 17u, 529u, (time >> 16) & 0x7FFF, (time >> 10) & 63,
         time & 1023);  // UiMovie::SetText
  for (uint32_t row = first_row; row < 5; row++) {
    if (position == 0 ? (row == 0 || row == 1) : (position == 1 && row == 0)) {
      continue;
    }
    if (entry >= board_start()) {
      return;
    }
    MovieNode* line = UiMovieFindNode(movie, -1, int32_t(row) + 23);
    line->visible = 1;
    const bool read = Global(kRankRead) != 0;
    const LeaderboardRow* rank_entry = read ? RankRowOf(uint32_t(entry)) : nullptr;
    SetNodeText(g, movie, ChildOf(line, 0), 8, read ? uint32_t(rank_entry->rank) : 0xFFFFFFFFu);
    g.Call(sub_8211CA68, movie, ChildOf(line, 1),
           read ? AddressOf(rank_entry->name) : 0u);  // UiMovie::SetNameText
    MovieNode* logo = ChildOf(ChildOf(line, 2), 0);
    const int32_t car = read ? int32_t(rank_entry->columns->column[1].Word()) : -1;
    PictureOf(logo)->texture_entry = LeaderboardCarLogo(car);
    u32_be minutes = 0;
    u32_be seconds = 0;
    u32_be thousandths = 0;
    Kind6MenuRankingTime(uint32_t(entry), &minutes, &seconds, &thousandths);
    SetNodeText(g, movie, ChildOf(line, 6), 529, minutes, seconds, thousandths);
    entry++;
  }
}

// Kind6Menu::SetUpList (sub_8221BD88): the replay list (up to nine shown of
// the slots, wrapping), its highlight, rows and the picked slot's details.
void Kind6MenuSetUpList(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  const ReplaySlots* slots = Slots();
  const int32_t count = slots->count;
  const uint32_t entries = slots->entries;
  UiMovie* movie = MainMovie();
  InitScreenListInFrame(g, &Menu()->replay_list, uint32_t(count), uint32_t(count < 9 ? count : 9), 1,
                        frame);
  const uint32_t selection = Menu()->replay_list.selection;
  const float y = float(int32_t(selection * 40));
  ChildOf(UiMovieFindNode(movie, 14, 2), 0)->y = y;
  Kind6MenuShowList(g);
  Kind6MenuShowReplay(g, guest::Element<ReplaySlot>(entries, selection));
}

// Kind6Menu::SetUpTexts (sub_8221BE50): the menu's rows, the board's lines
// hidden, panel A, the course's and night's texts, the course and the help.
void Kind6MenuSetUpTexts(Guest& g, Kind6Menu* menu) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MovieOf(menu->main_movie);
  static constexpr uint32_t kRows[4] = {1966, 1962, 1963, 115};
  for (uint32_t i = 0; i < 4; i++) {
    SetSceneText(g, movie, 3, 5 + i, kRows[i]);
  }
  for (int32_t i = 0; i < 5; i++) {
    UiMovieFindNode(movie, -1, 23 + i)->visible = 0;
  }
  Kind6MenuShowPanelA(g);
  static constexpr uint32_t kCourseNames[8] = {396, 397, 398, 399, 402, 403, 405, 404};
  const uint32_t course = Global(kRaceCourse);
  SetSceneText(g, movie, -1, 21, course <= 7 ? kCourseNames[course] : 0);
  SetSceneText(g, movie, -1, 22, Global(kRaceAtNight) == 0 ? 1 : 0);
  HideNode(g, movie, -1, 17);
  HideNode(g, movie, -1, 16);
  Kind6MenuShowCourse(g);
  Kind6MenuShowHelp(g);
}

// ---- The main steps (Draw's): the started word; true once done

// Step 0, Intro: the opening (named 123) then the menu's loops (124, 0, 68, 47).
bool Kind6MenuIntro(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  if (*started == 0) {
    *started = 1;
    UiMovie* movie = MainMovie();
    UiMovieFinishAll(g, movie);
    PlayNamed(g, movie, 123);
    Menu()->shown = 1;
  }
  const bool done = RunMovie(g, MainMovie()) == 0;
  if (done) {
    UiMovie* movie = MainMovie();
    for (int32_t named : {124, 0, 68, 47}) {
      PlayNamed(g, movie, named);
      LoopLastStarted(g, movie);
    }
  }
  return done;
}

// Step 1, Show: named 7 looping.
bool Kind6MenuShow(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  if (*started == 0) {
    *started = 1;
    UiMovie* movie = MainMovie();
    PlayNamed(g, movie, 7);
    LoopLastStarted(g, movie);
  }
  RunMovie(g, MainMovie());
  return true;
}

// Step 2, RunToEnd.
bool Kind6MenuRunToEnd(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 96);
  if (*started == 0) {
    *started = 1;
  }
  return RunMovie(g, MainMovie()) == 0;
}

// Step 3, MoveMain: the main cursor moved: the highlights swapped, the bar
// moved (wrapping jumps it; else the arrows, 17 up and 18 down), the help.
bool Kind6MenuMoveMain(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  if (*started == 0) {
    *started = 1;
    UiMovie* movie = MainMovie();
    const int32_t row = Menu()->cursor.row;
    const int32_t previous = Menu()->cursor.previous_row;
    FinishNamed(g, movie, 17);
    FinishNamed(g, movie, 18);
    FinishNamed(g, movie, previous + 7);
    PlayNamed(g, movie, row + 7);
    LoopLastStarted(g, movie);
    if (row == 0 && previous == 3) {
      Kind6MenuPlaceHighlight(0);
    } else if (previous == 0 && row == 3) {
      Kind6MenuPlaceHighlight(120);
    } else if (Menu()->cursor.moved == -1) {
      PlayNamed(g, movie, 17);
    } else if (Menu()->cursor.moved == 1) {
      PlayNamed(g, movie, 18);
    }
    ShowRowHelp(g, movie);
  }
  RunMovie(g, MainMovie());
  return true;
}

// Step 4, OpenList: the replay list's opening (named 126) and set-up; once
// it has run, the picked row's highlight looping.
bool Kind6MenuOpenList(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MainMovie();
  if (*started == 0) {
    *started = 1;
    PlayNamed(g, movie, 126);
    Kind6MenuSetUpList(g);
  }
  const bool done = RunMovie(g, MainMovie()) == 0;
  if (done) {
    const int32_t named = int32_t(Menu()->replay_list.selection) + 72;
    PlayNamed(g, movie, named);
    LoopNamed(movie, named);
  }
  return done;
}

// Step 5, CloseList: the picked row's highlight ended, the list's close
// (named 127) played.
bool Kind6MenuCloseList(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MainMovie();
  if (*started == 0) {
    *started = 1;
    FinishNamed(g, movie, int32_t(Menu()->replay_list.selection) + 72);
    PlayNamed(g, MainMovie(), 127);
  }
  return RunMovie(g, MainMovie()) == 0;
}

// Step 6, MoveList: the list's highlight moved and the slot shown; a scroll
// redraws the rows (the arrows' animations 82, 83 and 94, 95).
bool Kind6MenuMoveList(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);
  if (*started == 0) {
    *started = 1;
    MenuList* list = &Menu()->replay_list;
    UiMovie* movie = MainMovie();
    const int32_t selection = int32_t(list->selection);
    const int32_t previous = int32_t(list->previous_selection);
    const int32_t first = int32_t(list->unknown_4[0]);
    const int32_t scrolled = first - int32_t(list->unknown_4[1]);
    const uint32_t wrapped = list->unknown_32;
    const uint32_t entries = Slots()->entries;
    FinishNamed(g, movie, previous + 72);
    PlayNamed(g, movie, selection + 72);
    LoopNamed(movie, selection + 72);
    Kind6MenuShowReplay(g, guest::Element<ReplaySlot>(entries, uint32_t(first + selection)));
    FinishNamed(g, movie, 82);
    FinishNamed(g, movie, 83);
    MovieNode* group = UiMovieFindNode(movie, 14, 2);
    if (wrapped != 0) {
      const float y = float(int32_t(selection * 40));
      ChildOf(group, 0)->y = y;
    } else {
      const int32_t move = int32_t(list->unknown_24[0]);
      if (move < 0) {
        SetNodeText(g, movie, ChildOf(group, 15), 472,
                    uint32_t(guest::Element<ReplaySlot>(entries, uint32_t(first))->number));
        PlayNamed(g, movie, 82);
      } else if (move > 0) {
        SetNodeText(g, movie, ChildOf(group, 14), 472,
                    uint32_t(guest::Element<ReplaySlot>(entries, uint32_t(first + 9))->number));
        PlayNamed(g, movie, 83);
      }
    }
    if (scrolled != 0) {
      FinishNamed(g, movie, 95);
      FinishNamed(g, movie, 94);
      Kind6MenuShowList(g);
      PlayNamed(g, movie, scrolled > 0 ? 95 : 94);
    }
  }
  RunMovie(g, MainMovie());
  return true;
}

// Step 7, BackToQuit: the cursor jumped to the quit row.
bool Kind6MenuBackToQuit(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MainMovie();
  if (*started == 0) {
    MenuCursor& cursor = Menu()->cursor;
    const int32_t row = cursor.row;
    cursor.row = 3;
    cursor.previous_row = row;
    const int32_t quit = Menu()->cursor.row;
    FinishNamed(g, movie, 17);
    FinishNamed(g, movie, 18);
    for (int32_t i = 0; i < 4; i++) {
      FinishNamed(g, movie, i + 7);
    }
    PlayNamed(g, movie, quit + 7);
    LoopLastStarted(g, movie);
    Kind6MenuPlaceHighlight(120);
    ShowRowHelp(g, movie);
    *started = 1;
  }
  RunMovie(g, MainMovie());
  return true;
}

// ---- The dialog steps

// Dialog step 0, OpenQuestion: yes and no, the dialog's text, the opening
// (named 5); once open, the row's highlight looping.
bool Kind6MenuOpenQuestion(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MovieOf(Menu()->question_movie);
  if (*started == 0) {
    SetSceneText(g, movie, 1, 3, 2);
    SetSceneText(g, movie, 1, 4, 3);
    SetSceneText(g, movie, -1, 0, Menu()->text);
    PlayNamed(g, movie, 5);
    Menu()->ready = 0;
    Menu()->dialog = kDialogQuestion;
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    FinishNamed(g, movie, 1);
    FinishNamed(g, movie, 2);
    PlayNamed(g, movie, int32_t(Menu()->dialog_cursor.row) + 1);
    LoopLastStarted(g, movie);
  }
  return done;
}

// Dialog step 1, CloseQuestion: closed (named 6); the menu ready again.
bool Kind6MenuCloseQuestion(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MovieOf(Menu()->question_movie);
  if (*started == 0) {
    FinishNamed(g, movie, 1);
    FinishNamed(g, movie, 2);
    PlayNamed(g, movie, 6);
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    Menu()->dialog = kNoDialog;
    Menu()->ready = 1;
    Menu()->cancelled = 0;
  }
  return done;
}

// Dialog step 4, MoveQuestion: the row's highlight moved.
bool Kind6MenuMoveQuestion(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MovieOf(Menu()->question_movie);
  if (*started == 0) {
    FinishNamed(g, movie, 1);
    FinishNamed(g, movie, 2);
    PlayNamed(g, movie, int32_t(Menu()->dialog_cursor.row) + 1);
    LoopNamed(movie, int32_t(Menu()->dialog_cursor.row) + 1);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// Dialog step 5, OpenWaiting: the wait's text and opening (13), its spinner
// (named 0) looping.
bool Kind6MenuOpenWaiting(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MovieOf(Menu()->waiting_movie);
  if (*started == 0) {
    MovieNode* text = Child(reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 0, 2)), 0);
    SetNodeText(g, movie, text, Menu()->text);
    PlayNamed(g, movie, 13);
    FinishNamed(g, movie, 0);
    PlayNamed(g, movie, 0);
    LoopNamed(movie, 0);
    Menu()->dialog = kDialogWaiting;
    Menu()->ready = 0;
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// Dialog step 6, CloseWaiting: closed (15); the spinner ended.
bool Kind6MenuCloseWaiting(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MovieOf(Menu()->waiting_movie);
  if (*started == 0) {
    PlayNamed(g, movie, 15);
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    Menu()->dialog = kNoDialog;
    Menu()->ready = 1;
    FinishNamed(g, movie, 0);
  }
  return done;
}

// Dialog step 2, OpenMessage: the message's text and opening (named 2).
bool Kind6MenuOpenMessage(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MovieOf(Menu()->message_movie);
  if (*started == 0) {
    SetSceneText(g, movie, -1, 0, Menu()->text);
    PlayNamed(g, movie, 2);
    Menu()->ready = 0;
    Menu()->dialog = kDialogMessage;
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// Dialog step 3, CloseMessage: closed (named 3); the menu ready again.
bool Kind6MenuCloseMessage(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MovieOf(Menu()->message_movie);
  if (*started == 0) {
    PlayNamed(g, movie, 3);
    PlayMenuSound(g, kSoundOpen);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    Menu()->dialog = kNoDialog;
    Menu()->ready = 1;
  }
  return done;
}

// ---- The main pages (Update's): 0 except AnswerPage's mode

// Page 0, MainPage: the menu's rows: the ranking (rows 0, 1: the upload
// asked; Xbox Live: request 4109), saving the replay (2), quitting (3);
// back jumps to the quit row; a move animates.
uint32_t Kind6MenuMainPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (Menu()->ready == 0) {
    return 0;
  }
  MenuCursorUpdate(g, &Menu()->cursor);
  if (MenuCursorPressed(g, &Menu()->cursor, kMenuAccept)) {
    game::OnlineSetState(g, kRequestUpload);
    PlayMenuSound(g, kSoundAccept);
    switch (uint32_t(Menu()->cursor.row)) {
      case 0:
      case 1:
        GoDialog(kNoDialogPage);
        GoMain(kAnswerPage);
        break;
      case 2:
        GoMain(kSavePage);
        GoDialog(kNoDialogPage);
        g.Call(sub_8228CA98);
        RaceDialogStartSave(g);
        break;
      case 3:
        RaceDialogOpen(g, 2, 0);
        GoMain(kQuitPage);
        GoDialog(kNoDialogPage);
        break;
      default:
        break;
    }
  } else if (MenuCursorPressed(g, &Menu()->cursor, kMenuCancel)) {
    GoMain(kMainPage, kBackToQuitStep);
  } else if (Menu()->cursor.moved != 0) {
    GoMain(kMainPage, kMoveStep);
    PlayMenuSound(g, kSoundMoved);
  }
  return 0;
}

// Page 1, AnswerPage: the menu's mode from the row (1 and 2 the ranking's
// kinds, 3 otherwise), the request told which; answered to the race.
uint32_t Kind6MenuAnswerPage() {
  uint32_t mode = 3;
  switch (uint32_t(Menu()->cursor.row)) {
    case 0:
      mode = 1;
      Request()->unknown_236 = 0;
      break;
    case 1:
      mode = 2;
      Request()->unknown_236 = 0;
      break;
    case 3:
      Request()->unknown_236 = 1;
      break;
    default:
      break;
  }
  Global(kKind6MenuMode) = mode;
  return mode;
}

// Page 2, SlotPage: the replay list's input (no storage: the save shown
// saving); accept saves to the slot, back returns to the menu.
uint32_t Kind6MenuSlotPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (g.Call(sub_8228CDD0, 0u) == 1) {  // SaveDevice::Missing (hooked by the autosave)
    RaceDialogShowSaving(g);
    GoMain(kSavingPage);
  }
  MenuList* list = &Menu()->replay_list;
  MenuListUpdate(g, list);
  if (MenuListAccepted(g, &Menu()->replay_list)) {
    GoMain(kOverwritePage);
    Kind6MenuSaveReplay(g);
  } else if (MenuListCancelled(g, &Menu()->replay_list)) {
    GoMain(kMainPage, kCloseListStep);
  } else {
    const MenuList* moved = &Menu()->replay_list;
    if (moved->unknown_24[0] != 0 || moved->unknown_4[0] - moved->unknown_4[1] != 0) {
      GoMain(kSlotPage, kMoveListStep);
    }
  }
  return 0;
}

// Page 3, SavePage: the save dialog's answer: 1 the list (opened), 2 back to
// the menu ready (the save buffers freed).
uint32_t Kind6MenuSavePage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    GoMain(kSlotPage, kOpenListStep);
  } else if (answer == 2) {
    Menu()->ready = 1;
    GoMain(kMainPage);
    g.Call(sub_8228CCE0);  // SaveBuffers::Destroy
  }
  return 0;
}

// Page 4, OverwritePage: the overwrite question's answer.
uint32_t Kind6MenuOverwritePage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    GoMain(kSlotPage);
    Kind6MenuSetUpList(g);
  } else if (answer == 2) {
    g.Call(sub_8228CCE0);  // SaveBuffers::Destroy
    GoMain(kMainPage, kCloseListStep);
  }
  return 0;
}

// Page 5, SavingPage: back to the menu once the save has ended.
uint32_t Kind6MenuSavingPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (RaceDialogUpdate(g) != 0) {
    g.Call(sub_8228CCE0);  // SaveBuffers::Destroy
    GoMain(kMainPage, kCloseListStep);
  }
  return 0;
}

// Page 6, Ranked: a time better than the board's goes up (request 4111,
// the upload asked; page 8 waits for it), else the board's read (page 7).
uint32_t Kind6MenuRankedPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  OnlineMatch* request = Request();
  if (uint64_t(request->board_time) > uint64_t(request->race_time)) {
    game::OnlineSetState(g, kRequestRanked);
    Request()->next_request = 1;
    Request()->upload = 0;
    GoMain(kUploadWaitPage);
    Menu()->ranking_shown = 1;
  } else {
    GoMain(kRankingReadPage);
    Menu()->ranking_shown = 0;
  }
  return 0;
}

// The stats read failed: the message 57 (its accept: 1, back to the menu).
void ReadFailed() {
  GoMain(kIdlePage);
  GoDialog(kMessagePage, kCloseWaitingStep, kOpenMessageStep);
  Menu()->request_started = 0;
  Menu()->text = 57;
  Menu()->after_message = 1;
}

// Page 12, RankingPage: the board's read started (Xbox Live: request 4112,
// sub_82290050) unless one runs; read (2): page 6 with the player's
// position and the rows; 3: ranked anyway (as page 6's upload); worse: the
// failure's message.
uint32_t Kind6MenuRankingPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);
  OnlineMatch* request = Request();
  if (request->read_pending == 0 && Menu()->request_started == 0) {
    game::OnlineSetState(g, kRequestRead);
    game::LeaderboardReadBoard(g, request, 0, uint64_t(Request()->user_id));
    Menu()->request_started = 1;
    request = Request();
  }
  const uint32_t status = request->status;
  if (status < 2) {
    return 0;
  }
  if (status == 2) {
    GoMain(kRankedPage);
    Menu()->player_position = int32_t(PlayerPosition());
    Menu()->board_rows = Global(kRankRead) != 0 ? int32_t(RankReadOf()->count) : -1;
    Menu()->request_started = 0;
  } else if (status == 3) {
    game::OnlineSetState(g, kRequestRanked);
    Request()->next_request = 1;
    GoMain(kUploadWaitPage);
    Menu()->ranking_shown = 1;
    Menu()->request_started = 0;
  } else {
    ReadFailed();
  }
  return 0;
}

// Page 7, RankingReadPage: the board's read (the wait shown while the menu
// is ready); read: page 9 shows it; failed: the message.
uint32_t Kind6MenuRankingReadPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);
  OnlineMatch* request = Request();
  if (Menu()->cancelled != 0) {
    return 0;
  }
  if (Menu()->request_started == 0) {
    game::OnlineSetState(g, kRequestRead);
    game::LeaderboardReadBoard(g, request, 0, uint64_t(Request()->user_id));
    if (Menu()->ready != 0) {
      Menu()->text = 44;
      GoDialog(kIdleDialogPage, kOpenWaitingStep);
    }
    Menu()->request_started = 1;
    request = Request();
  }
  const uint32_t status = request->status;
  if (status <= 1) {
    return 0;
  }
  if (status == 2) {
    if (Menu()->ready == 0) {
      GoDialog(kNoDialogPage, kCloseWaitingStep);
    }
    GoMain(kRankingShownPage);
    Menu()->request_started = 0;
  } else {
    if (Menu()->ready == 0) {
      GoDialog(kMessagePage, kCloseWaitingStep, kOpenMessageStep);
    }
    GoMain(kIdlePage);
    Menu()->request_started = 0;
    Menu()->text = 57;
    Menu()->after_message = 1;
  }
  return 0;
}

// Page 8, UploadWait: once the upload has an answer (state 1 on the
// request's +224): at most 20 rows from the top the question (48) or the
// notice (49) of being ranked; worse, page 7.
uint32_t Kind6MenuUploadWaitPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  OnlineMatch* request = Request();
  if (request->stats_written == 0 || request->upload != 1) {
    return 0;
  }
  const uint32_t position = PlayerPosition();
  request = Request();
  if (position <= 19) {
    if (request->privilege != 0) {
      GoMain(kIdlePage);
      Menu()->ranking_shown = 1;
      Menu()->text = 48;
      Menu()->answer = 1;
      GoDialog(kWaitingPage, kCloseWaitingStep);
      Kind6MenuShowPanelB(g);
    } else {
      GoMain(kIdlePage);
      Menu()->ranking_shown = 1;
      Menu()->after_message = 3;
      Menu()->text = 49;
      GoDialog(kMessagePage, kCloseWaitingStep, kOpenMessageStep);
      Request()->upload = 2;
      Kind6MenuShowPanelA(g);
    }
  } else {
    request->upload = 3;
    Menu()->ranking_shown = 1;
    GoMain(kRankingReadPage);
  }
  return 0;
}

// Page 9, RankingShown: the board shown once the menu is ready.
uint32_t Kind6MenuRankingShownPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (Menu()->ready != 0) {
    Kind6MenuShowRanking(g);
    GoMain(kMainPage);
    GoDialog(kNoDialogPage);
    Kind6MenuShowPanelA(g);
  }
  return 0;
}

// Page 10, UploadResultPage: sent (0): page 14 with the wait; failed (4):
// the message 52.
uint32_t Kind6MenuUploadResultPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t upload = Request()->upload;
  if (upload == 0) {
    GoMain(kMessageBackPage);
    GoDialog(kWaitingPage, kCloseWaitingStep);
  } else if (upload == 4) {
    GoMain(kIdlePage);
    GoDialog(kMessagePage, kCloseWaitingStep, kOpenMessageStep);
    Menu()->text = 52;
    Menu()->after_message = 2;
    Kind6MenuShowPanelA(g);
  }
  return 0;
}

// Page 13, QuitPage: the quit question's answer: 1 the answer page, 2 back.
uint32_t Kind6MenuQuitPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    GoMain(kAnswerPage);
  } else if (answer == 2) {
    GoMain(kMainPage);
  }
  return 0;
}

// Page 14, MessageBackPage: once ready, the message 51 (its accept: 0).
uint32_t Kind6MenuMessageBackPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (Menu()->ready != 0) {
    GoMain(kIdlePage);
    GoDialog(kMessagePage, kOpenMessageStep);
    Menu()->text = 51;
    Menu()->after_message = 0;
    Kind6MenuShowPanelA(g);
  }
  return 0;
}

// ---- The dialog pages

// Dialog page 1, QuestionPage: yes uploads (the question 50, answer 2), no
// or back cancels (the board's read, the upload marked done); a move
// animates.
void Kind6MenuQuestionPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  MenuCursor* cursor = &Menu()->dialog_cursor;
  MenuCursorUpdate(g, cursor);
  bool cancel = false;
  if (MenuCursorPressed(g, &Menu()->dialog_cursor, kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    if (Menu()->dialog_cursor.row == 0) {
      GoMain(kIdlePage);
      GoDialog(kQuestionAnswerPage, kCloseQuestionStep);
      Menu()->text = 50;
      Menu()->answer = 2;
    } else if (Menu()->dialog_cursor.row == 1) {
      cancel = true;
    }
  } else if (MenuCursorPressed(g, &Menu()->dialog_cursor, kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    cancel = true;
  }
  if (cancel) {
    Menu()->request_started = 0;
    GoMain(kRankingReadPage);
    GoDialog(kNoDialogPage, kCloseQuestionStep);
    Request()->upload = 3;
    Menu()->cancelled = 1;
  }
  if (Menu()->dialog_cursor.moved != 0) {
    PlayMenuSound(g, kSoundMoved);
    GoDialog(kQuestionPage, kMoveQuestionStep);
  }
}

// Dialog page 2, QuestionAnswerPage: 1 closes the question; 2 starts the
// upload (page 10) with the wait.
void Kind6MenuQuestionAnswerPage() {
  const uint32_t answer = Menu()->answer;
  if (answer == 1) {
    GoDialog(kQuestionPage, kOpenQuestionStep);
  } else if (answer == 2) {
    Request()->upload = 2;
    GoMain(kUploadResultPage);
    GoDialog(kIdleDialogPage, kOpenWaitingStep);
  }
}

// Dialog page 3, MessagePage: accept closes the message: 1 shows the time
// alone and the menu; others the board's read again (the wait 44).
void Kind6MenuMessagePage(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  if (!MenuCursorPressed(g, &Menu()->dialog_cursor, kMenuAccept)) {
    return;
  }
  PlayMenuSound(g, kSoundAccept);
  const uint32_t after = Menu()->after_message;
  if (after == 1) {
    Kind6MenuShowTimeOnly(g);
    GoMain(kMainPage);
    GoDialog(kNoDialogPage, kCloseMessageStep);
  } else if (after <= 3) {
    Menu()->request_started = 0;
    Menu()->text = 44;
    GoMain(kRankingReadPage);
    GoDialog(kIdleDialogPage, kCloseMessageStep, kOpenWaitingStep);
  }
}

// Dialog page 4, WaitingPage: answer 1 opens the question.
void Kind6MenuWaitingPage() {
  if (Menu()->answer == 1) {
    GoDialog(kQuestionPage, kOpenQuestionStep);
  }
}

// ---- The menu

// Kind6Menu::Close (sub_82219EC8): the four movies finished.
void Kind6MenuClose(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  Kind6Menu* menu = Menu();
  for (const u32_be* movie : {&menu->main_movie, &menu->question_movie, &menu->message_movie,
                              &menu->waiting_movie}) {
    if (*movie != 0) {
      UiMovieFinishAll(g, MovieOf(*movie));
    }
    menu = Menu();
  }
}

// Kind6Menu::Open (sub_8221C7D0): the race's record (its time at most
// 59:59.999), the movies, the pages and cursors; online the ranking's read
// first (page 12 with the wait) and the race's time in ms for the upload.
void Kind6MenuOpen(Guest& g, Kind6Menu* menu, uint32_t record) {
  guest::StackFrame frame(g.ctx, 160);
  constexpr uint32_t kTimeLimit = 0x003BEFE7;  // 59:59.999
  g.Call(sub_8258CB90, menu, record, uint32_t(sizeof(Kind6Record)));  // memcpy
  uint32_t time = menu->record.time;
  if ((time & 0x7FFF0000) >= 0x003C0000) {
    time = (time & 0x80000000) | kTimeLimit;
    menu->record.time = time;
  }
  menu->main_movie = AddressOf(FindMovie(17));
  menu->question_movie = AddressOf(FindMovie(20));
  menu->message_movie = AddressOf(FindMovie(21));
  menu->waiting_movie = AddressOf(FindMovie(14));
  if (Online(Global(kKind6MenuMode))) {
    for (const u32_be* movie : {&menu->main_movie, &menu->question_movie, &menu->message_movie,
                                &menu->waiting_movie}) {
      ResetPose(g, MovieOf(*movie));
    }
  }
  ScreenPagesInit(&menu->pages, 0);
  ScreenPagesInit(&menu->dialog_pages, 0);
  Menu()->shown = 0;
  if (Online(Global(kKind6MenuMode))) {
    menu->text = 44;
    Go(&menu->pages, kRankingPage, kIntroStep, kShowStep);
    Go(&menu->dialog_pages, kIdleDialogPage, kOpenWaitingStep, kNoPage);
  } else {
    Go(&menu->pages, kMainPage, kNoPage, kNoPage);
  }
  MenuCursor& cursor = menu->cursor;
  cursor.first_row = 0;
  cursor.row = 0;
  cursor.previous_row = 0;
  cursor.moved = 0;
  cursor.last_row = 3;
  cursor.wraps = 1;
  cursor.wrapped = 0;
  cursor.unknown_48 = 0;
  cursor.unknown_52 = 0;
  cursor.side = 0;
  cursor.player = 0;
  cursor.up_down_locked = 0;
  cursor.left_right_step_rows = 0;
  cursor.shoulders_step_rows = 0;
  InitScreenListInFrame(g, &menu->replay_list, 4, 4, 1, frame);
  MenuCursor& question = menu->dialog_cursor;
  question.first_row = 0;
  question.last_row = 1;
  question.wraps = 1;
  question.row = 0;
  question.previous_row = 0;
  question.moved = 0;
  question.wrapped = 0;
  question.unknown_48 = 0;
  question.unknown_52 = 0;
  question.side = 0;
  question.player = 0;
  question.up_down_locked = 0;
  question.left_right_step_rows = 0;
  question.shoulders_step_rows = 0;
  if (Online(Global(kKind6MenuMode))) {
    const uint32_t t = menu->record.time;
    const uint64_t ms = uint64_t(uint32_t(((t >> 16) & 0x7FFF) * 60000)) +
                        uint64_t(uint32_t(((t >> 10) & 63) * 1000)) + (t & 0x3FF);
    Request()->race_time = ms;
  }
  if (Online(Global(kKind6MenuMode))) {
    menu->unknown_304 = 0;
    menu->player_position = 0;
    menu->board_rows = 0;
    menu->ranking_shown = 0;
    menu->request_started = 0;
    menu->waiting = 0;
    menu->cancelled = 0;
    menu->after_message = 0;
    menu->answer = 0;
    menu->dialog = kNoDialog;
    menu->done = 0;
  }
  menu->ready = 1;
  Kind6MenuSetUpTexts(g, menu);
  if (Online(Global(kKind6MenuMode))) {
    Kind6MenuHidePanels(g);
  }
}

// Kind6Menu::Draw (sub_8221CAE8): the main step (or the movie run once
// shown), the race dialog over the save pages, then the dialog's step (or
// its movie run); with the results' wait seen, the dialog closed and the
// menu idle.
void Kind6MenuDraw(Guest& g, Kind6Menu* menu) {
  guest::StackFrame frame(g.ctx, 144);
  const int32_t step = menu->pages.pending;
  if (step >= 0) {
    bool done = false;
    u32_be* started = &menu->pages.unknown_24;
    switch (step) {
      case kIntroStep: done = Kind6MenuIntro(g, started); break;
      case kShowStep: done = Kind6MenuShow(g, started); break;
      case kRunToEndStep: done = Kind6MenuRunToEnd(g, started); break;
      case kMoveStep: done = Kind6MenuMoveMain(g, started); break;
      case kOpenListStep: done = Kind6MenuOpenList(g, started); break;
      case kCloseListStep: done = Kind6MenuCloseList(g, started); break;
      case kMoveListStep: done = Kind6MenuMoveList(g, started); break;
      case kBackToQuitStep: done = Kind6MenuBackToQuit(g, started); break;
      default:
        // Past the table (never started): the original calls a word of its
        // frame; this does nothing.
        break;
    }
    ScreenPagesFinish(&menu->pages, done);
  } else if (Menu()->shown != 0) {
    RunMovie(g, MovieOf(menu->main_movie));
  }
  const int32_t page = menu->pages.page;
  if ((page >= 3 && page <= 5) || page == 13) {
    RaceDialogDraw(g);
  }

  const int32_t dialog_step = menu->dialog_pages.pending;
  if (dialog_step != kNoPage) {
    bool done = true;
    if (dialog_step >= 0) {
      done = false;
      u32_be* started = &menu->dialog_pages.unknown_24;
      switch (dialog_step) {
        case kOpenQuestionStep: done = Kind6MenuOpenQuestion(g, started); break;
        case kCloseQuestionStep: done = Kind6MenuCloseQuestion(g, started); break;
        case kOpenMessageStep: done = Kind6MenuOpenMessage(g, started); break;
        case kCloseMessageStep: done = Kind6MenuCloseMessage(g, started); break;
        case kMoveQuestionStep: done = Kind6MenuMoveQuestion(g, started); break;
        case kOpenWaitingStep: done = Kind6MenuOpenWaiting(g, started); break;
        case kCloseWaitingStep: done = Kind6MenuCloseWaiting(g, started); break;
        default:
          break;
      }
    }
    ScreenPagesFinish(&menu->dialog_pages, done);
    return;
  }
  if (Menu()->shown != 0) {
    const int32_t dialog_page = menu->dialog_pages.page;
    if (dialog_page > 0) {
      if (dialog_page <= 2) {
        RunMovie(g, MovieOf(menu->question_movie));
      } else if (dialog_page <= 4) {
        RunMovie(g, MovieOf(menu->message_movie));
      } else if (dialog_page == 5) {
        RunMovie(g, MovieOf(menu->waiting_movie));
      }
    }
  }
  if (Menu()->waiting != 0) {
    Request()->upload = 3;
    Menu()->waiting = 0;
    Kind6Menu* shown = Menu();
    switch (uint32_t(shown->dialog)) {
      case kDialogQuestion:
        Go(&shown->dialog_pages, kNoDialogPage, kCloseQuestionStep, kNoPage);
        GoMain(kIdlePage);
        break;
      case kDialogMessage:
        Go(&shown->dialog_pages, kNoDialogPage, kCloseMessageStep, kNoPage);
        GoMain(kIdlePage);
        break;
      case kDialogWaiting:
        Go(&shown->dialog_pages, kNoDialogPage, kCloseWaitingStep, kNoPage);
        GoMain(kIdlePage);
        break;
      case kNoDialog:
        Go(&shown->pages, kIdlePage, kNoPage, kNoPage);
        break;
      default:
        break;
    }
  }
}

// Kind6Menu::Update (sub_8221CD70): a finished menu idles (the wait 44);
// then the dialog's page and the main page run (their pages as they were
// before); the main page's answer returned.
uint32_t Kind6MenuUpdate(Guest& g, Kind6Menu* menu) {
  guest::StackFrame frame(g.ctx, 304);
  const int32_t page = menu->pages.page;
  const int32_t dialog_page = menu->dialog_pages.page;
  if (menu->done != 0) {
    menu->text = 44;
    Go(&menu->pages, kRankingReadPage, kNoPage, kNoPage);
    Go(&menu->dialog_pages, kIdleDialogPage, kOpenWaitingStep, kNoPage);
    menu->done = 0;
    menu->request_started = 0;
  }
  switch (dialog_page) {
    case kQuestionPage: Kind6MenuQuestionPage(g); break;
    case kQuestionAnswerPage: Kind6MenuQuestionAnswerPage(); break;
    case kMessagePage: Kind6MenuMessagePage(g); break;
    case kWaitingPage: Kind6MenuWaitingPage(); break;
    default:
      // Pages 0 and 5 answer 0; -1 none; past the table (never shown) the
      // original calls a word of its frame.
      break;
  }
  switch (page) {
    case kMainPage: return Kind6MenuMainPage(g);
    case kAnswerPage: return Kind6MenuAnswerPage();
    case kSlotPage: return Kind6MenuSlotPage(g);
    case kSavePage: return Kind6MenuSavePage(g);
    case kOverwritePage: return Kind6MenuOverwritePage(g);
    case kSavingPage: return Kind6MenuSavingPage(g);
    case kRankedPage: return Kind6MenuRankedPage(g);
    case kRankingReadPage: return Kind6MenuRankingReadPage(g);
    case kUploadWaitPage: return Kind6MenuUploadWaitPage(g);
    case kRankingShownPage: return Kind6MenuRankingShownPage(g);
    case kUploadResultPage: return Kind6MenuUploadResultPage(g);
    case kRankingPage: return Kind6MenuRankingPage(g);
    case kQuitPage: return Kind6MenuQuitPage(g);
    case kMessageBackPage: return Kind6MenuMessageBackPage(g);
    default:
      return 0;  // Page 11 answers 0; -1 none.
  }
}

}  // namespace game

using game::Kind6Menu;
using guest::At;
using guest::Guest;
using guest::u32_be;

#define SBX_KIND6_FALLBACK(name) \
  REX_FUNC_PROLOGUE();           \
  if (!game::On()) {             \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);            \
  (void)g;

// No arguments, nothing returned.
#define SBX_KIND6_CALL(name, call) \
  extern "C" REX_FUNC(name) {      \
    SBX_KIND6_FALLBACK(name)       \
    call;                          \
  }
SBX_KIND6_CALL(sub_82219EC8, game::Kind6MenuClose(g))
SBX_KIND6_CALL(sub_8221AD08, game::Kind6MenuHidePanels(g))
SBX_KIND6_CALL(sub_8221AD98, game::Kind6MenuShowPanelA(g))
SBX_KIND6_CALL(sub_8221ABE8, game::Kind6MenuShowPanelB(g))
SBX_KIND6_CALL(sub_8221AE78, game::Kind6MenuShowHelp(g))
SBX_KIND6_CALL(sub_8221AEF0, game::Kind6MenuShowCourse(g))
SBX_KIND6_CALL(sub_8221B118, game::Kind6MenuShowTimeOnly(g))
SBX_KIND6_CALL(sub_8221B218, game::Kind6MenuShowList(g))
SBX_KIND6_CALL(sub_8221B3A8, game::Kind6MenuSaveReplay(g))
SBX_KIND6_CALL(sub_8221BD88, game::Kind6MenuSetUpList(g))
SBX_KIND6_CALL(sub_8221BFB8, game::Kind6MenuShowRanking(g))
#undef SBX_KIND6_CALL

// The dialog pages: 0 in r3.
#define SBX_KIND6_DIALOG_PAGE(name, call) \
  extern "C" REX_FUNC(name) {             \
    SBX_KIND6_FALLBACK(name)              \
    call;                                 \
    ctx.r3.u64 = 0;                       \
  }
SBX_KIND6_DIALOG_PAGE(sub_8221C4E0, game::Kind6MenuQuestionPage(g))
SBX_KIND6_DIALOG_PAGE(sub_8221A0C0, game::Kind6MenuQuestionAnswerPage())
SBX_KIND6_DIALOG_PAGE(sub_8221C648, game::Kind6MenuMessagePage(g))
SBX_KIND6_DIALOG_PAGE(sub_8221A150, game::Kind6MenuWaitingPage())
#undef SBX_KIND6_DIALOG_PAGE

// The main pages: their answer in r3.
#define SBX_KIND6_PAGE(name, call)  \
  extern "C" REX_FUNC(name) {       \
    SBX_KIND6_FALLBACK(name)        \
    ctx.r3.u64 = call;              \
  }
SBX_KIND6_PAGE(sub_8221C2E8, game::Kind6MenuMainPage(g))
SBX_KIND6_PAGE(sub_82219F40, game::Kind6MenuAnswerPage())
SBX_KIND6_PAGE(sub_8221B860, game::Kind6MenuSlotPage(g))
SBX_KIND6_PAGE(sub_82219F98, game::Kind6MenuSavePage(g))
SBX_KIND6_PAGE(sub_8221C468, game::Kind6MenuOverwritePage(g))
SBX_KIND6_PAGE(sub_8221A018, game::Kind6MenuSavingPage(g))
SBX_KIND6_PAGE(sub_82219B38, game::Kind6MenuRankedPage(g))
SBX_KIND6_PAGE(sub_82219D68, game::Kind6MenuRankingReadPage(g))
SBX_KIND6_PAGE(sub_8221B5C0, game::Kind6MenuUploadWaitPage(g))
SBX_KIND6_PAGE(sub_8221C270, game::Kind6MenuRankingShownPage(g))
SBX_KIND6_PAGE(sub_8221B708, game::Kind6MenuUploadResultPage(g))
SBX_KIND6_PAGE(sub_82219BF0, game::Kind6MenuRankingPage(g))
SBX_KIND6_PAGE(sub_8221A068, game::Kind6MenuQuitPage(g))
SBX_KIND6_PAGE(sub_8221B7D8, game::Kind6MenuMessageBackPage(g))
#undef SBX_KIND6_PAGE

// The steps: r3 the started word.
#define SBX_KIND6_STEP(name, step)                          \
  extern "C" REX_FUNC(name) {                               \
    SBX_KIND6_FALLBACK(name)                                \
    ctx.r3.u64 = step(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;   \
  }
SBX_KIND6_STEP(sub_8221A198, game::Kind6MenuIntro)
SBX_KIND6_STEP(sub_8221A2B0, game::Kind6MenuShow)
SBX_KIND6_STEP(sub_8221A338, game::Kind6MenuRunToEnd)
SBX_KIND6_STEP(sub_8221B948, game::Kind6MenuMoveMain)
SBX_KIND6_STEP(sub_8221C720, game::Kind6MenuOpenList)
SBX_KIND6_STEP(sub_8221A388, game::Kind6MenuCloseList)
SBX_KIND6_STEP(sub_8221BB90, game::Kind6MenuMoveList)
SBX_KIND6_STEP(sub_8221BA90, game::Kind6MenuBackToQuit)
SBX_KIND6_STEP(sub_8221A428, game::Kind6MenuOpenQuestion)
SBX_KIND6_STEP(sub_8221A538, game::Kind6MenuCloseQuestion)
SBX_KIND6_STEP(sub_8221A800, game::Kind6MenuOpenMessage)
SBX_KIND6_STEP(sub_8221A898, game::Kind6MenuCloseMessage)
SBX_KIND6_STEP(sub_8221A5E8, game::Kind6MenuMoveQuestion)
SBX_KIND6_STEP(sub_8221A680, game::Kind6MenuOpenWaiting)
SBX_KIND6_STEP(sub_8221A768, game::Kind6MenuCloseWaiting)
#undef SBX_KIND6_STEP

// Kind6Menu::SetCursorX: r3 the y.
extern "C" REX_FUNC(sub_8221B4E0) {
  SBX_KIND6_FALLBACK(sub_8221B4E0)
  game::Kind6MenuPlaceHighlight(ctx.r3.u32);
}

// Kind6Menu::ShowReplay: r3 the slot (0 none).
extern "C" REX_FUNC(sub_8221A920) {
  SBX_KIND6_FALLBACK(sub_8221A920)
  game::Kind6MenuShowReplay(g, At<game::ReplaySlot>(ctx.r3.u32));
}

// Kind6Menu::RankingTime: r3 the row, r4 to r6 the minutes, seconds and
// thousandths.
extern "C" REX_FUNC(sub_8221B538) {
  SBX_KIND6_FALLBACK(sub_8221B538)
  game::Kind6MenuRankingTime(ctx.r3.u32, At<u32_be>(ctx.r4.u32), At<u32_be>(ctx.r5.u32),
                             At<u32_be>(ctx.r6.u32));
}

// Kind6Menu::SetUpTexts: r3 the menu.
extern "C" REX_FUNC(sub_8221BE50) {
  SBX_KIND6_FALLBACK(sub_8221BE50)
  game::Kind6MenuSetUpTexts(g, At<Kind6Menu>(ctx.r3.u32));
}

// Kind6Menu::Open: r3 the menu, r4 the record.
extern "C" REX_FUNC(sub_8221C7D0) {
  SBX_KIND6_FALLBACK(sub_8221C7D0)
  game::Kind6MenuOpen(g, At<Kind6Menu>(ctx.r3.u32), ctx.r4.u32);
}

// Kind6Menu::Draw: r3 the menu.
extern "C" REX_FUNC(sub_8221CAE8) {
  SBX_KIND6_FALLBACK(sub_8221CAE8)
  game::Kind6MenuDraw(g, At<Kind6Menu>(ctx.r3.u32));
}

// Kind6Menu::Update: r3 the menu; the main page's answer.
extern "C" REX_FUNC(sub_8221CD70) {
  SBX_KIND6_FALLBACK(sub_8221CD70)
  ctx.r3.u64 = game::Kind6MenuUpdate(g, At<Kind6Menu>(ctx.r3.u32));
}
