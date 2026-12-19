// The split screen race's pause menu (race kind 4, PauseMenu4, UI movie 5;
// --native_race_screens): a list of up to six items by the pause's kind, the
// music and effects volume page, the confirm dialog and the answer the race HUD
// machine reads.

#include "base/settings.h"
#include "game/options_pages.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// [each] the object.
constexpr uint32_t kSplitPauseMenu = 0x826C7F88;
constexpr uint32_t kSplitPauseData = 0x826C7F8C;
constexpr uint32_t kSplitPausePages = 0x826C7F90;
constexpr uint32_t kSplitPauseList = 0x826C7F94;
// Each pause kind's item ids, six words (-1 ends them): 0 resume, 2 the
// volume page, 4 to 10 end the race after the confirm dialog.
constexpr uint32_t kPauseItems = 0x8200C9C0;
constexpr uint32_t kItemsPerKind = 6;

constexpr int32_t kPauseMovie = 5;
constexpr uint32_t kItemString = 1990;  // + the item's id.
constexpr uint32_t kNumberString = 8;
constexpr int32_t kMaxVolume = 15;

// Scenes of the movie: -1 the live scene, 4 the items, 6 the volume page.
constexpr int32_t kLiveScene = -1;
constexpr int32_t kItemScene = 4;
constexpr int32_t kVolumeScene = 6;

// Pages and transitions.
enum Page : int32_t { kMainPage = 0, kVolumePage = 1, kConfirmPage = 2, kAnswerPage = 3 };
enum Step : int32_t {
  kRunTen = 0,
  kOpenMain = 1,
  kShowMain = 2,
  kBackToMain = 3,
  kMoveMain = 4,
  kCloseMain = 5,
  kOpenVolume = 6,
  kShowVolumeRow = 7,
  kMoveVolume = 8,
  kSetVolume = 9,
  kCloseVolume = 10,
};

// Volume page rows: music, effects, then the last item (keep or defaults).
constexpr uint32_t kMusicRow = 0;
constexpr uint32_t kEffectsRow = 1;
constexpr uint32_t kLastRow = 2;

constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kBackSound = 2;
constexpr uint32_t kMoveSound = 4;
constexpr uint32_t kOpenSound = 6;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
SplitPauseData* Data() { return At<SplitPauseData>(Global(kSplitPauseData)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kSplitPausePages)); }
uint32_t List() { return Global(kSplitPauseList); }
uint32_t Movie() { return At<SplitPauseMenu>(Global(kSplitPauseMenu))->movie; }

int32_t ItemId(uint32_t kind, uint32_t index) {
  return *guest::Element<i32_be>(kPauseItems, kind * kItemsPerKind + index);
}

MovieNode* FindNode(uint32_t movie, int32_t scene, int32_t index) {
  return UiMovieFindNode(MovieAt(movie), scene, index);
}
MovieGroup* Group(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }

// MenuList::Selection and PreviousSelection.
uint32_t Selection(Guest& g) { return g.Call(sub_8242B828, List()); }
uint32_t PreviousSelection(Guest& g) { return g.Call(sub_8242B820, List()); }

void Go(Guest& g, int32_t page, int32_t step, int32_t after) {
  g.Call(sub_82209810, Global(kSplitPausePages), page, step, after);  // ScreenPages::Go
}

void PlaySound(Guest& g, uint32_t sound) { g.Call(sub_82110318, sound); }  // MenuSound::Play

// A volume row's loop animation on the volume scene: rows 1 and 2, the last
// item's 4 (defaults chosen) or 3; none past it.
int32_t VolumeRowAnimation(uint32_t row) {
  switch (row) {
    case kMusicRow:
      return 1;
    case kEffectsRow:
      return 2;
    case kLastRow:
      return Data()->defaults_chosen == 1 ? 4 : 3;
  }
  return -1;
}

// MenuList::Init with the menus' actions (accept and back on the frame, as
// the game passes them).
void InitList(Guest& g, uint32_t count) {
  guest::StackFrame frame(g.ctx, 128);
  *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
  *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
  g.Call(sub_82209868, List(), count, count, 1u, uint32_t(kMenuDown), uint32_t(kMenuUp),
         uint32_t(kMenuLeft), uint32_t(kMenuRight));
}

}  // namespace

// ---- Volumes

// The volumes from player 0's options (sign-extended bytes), the defaults 15.
void SplitPauseLoadVolumes() {
  SaveOptions& options = SaveDataOf(0)->options;
  Data()->music_volume = int8_t(options.music_volume);
  Data()->effects_volume = int8_t(options.effects_volume);
  Data()->default_music = kMaxVolume;
  Data()->default_effects = kMaxVolume;
}

void SplitPauseSaveVolumes() {
  SaveOptions& options = SaveDataOf(0)->options;
  options.music_volume = uint8_t(Data()->music_volume);
  options.effects_volume = uint8_t(Data()->effects_volume);
}

// Page 3: the volumes saved, the answer returned.
uint32_t SplitPauseAnswerPage() {
  SplitPauseSaveVolumes();
  return Data()->answer;
}

// A volume's number and its mark (children 4 to 18, the one at the volume).
void SplitPauseShowVolume(Guest& g, MovieGroup* group, int32_t volume) {
  SetScreenNodeText(g, Movie(), Child(group, 2), kNumberString, uint32_t(volume));
  for (int32_t i = 1; i <= kMaxVolume; i++) {
    Child(group, uint32_t(i + 3))->visible = i == volume ? 1 : 0;
  }
}

// The edits on the volume scene's nodes 5 (music) and 6 (effects): numbers,
// then bars.
void SplitPauseShowVolumes(Guest& g) {
  const uint32_t movie = Movie();
  SplitPauseShowVolume(g, Group(FindNode(movie, kVolumeScene, 5)), Data()->music_edit);
  SplitPauseShowVolume(g, Group(FindNode(movie, kVolumeScene, 6)), Data()->effects_edit);
}

void SplitPauseShowVolumeBars() {
  const uint32_t movie = Movie();
  ShowVolumeBar(Group(FindNode(movie, kVolumeScene, 5)), Data()->music_edit);
  ShowVolumeBar(Group(FindNode(movie, kVolumeScene, 6)), Data()->effects_edit);
}

// Left (-1) or right (1) on the selected row: a volume stepped within 0 to 15
// (a step past a bound stores the bound and answers false), or the last
// item's choice. True when something changed.
bool SplitPauseStepVolume(Guest& g) {
  const int32_t side = int32_t(At<MenuList>(List())->unknown_24[1]);
  const uint32_t row = Selection(g);
  if (side != -1 && side != 1) {
    return false;
  }
  // Only the bound on the side stepped is checked.
  auto step = [&](i32_be& volume) {
    volume = volume + side;
    if (side == -1 && volume < 0) {
      volume = 0;
      return false;
    }
    if (side == 1 && volume > kMaxVolume) {
      volume = kMaxVolume;
      return false;
    }
    return true;
  };
  switch (row) {
    case kMusicRow:
      return step(Data()->music_edit);
    case kEffectsRow:
      return step(Data()->effects_edit);
    case kLastRow: {
      SplitPauseData* data = Data();
      const uint32_t from = side == -1 ? 1 : 0;
      if (data->defaults_chosen == from) {
        data->defaults_chosen = 1 - from;
        return true;
      }
      return false;
    }
  }
  return false;
}

// The arrow beside the volume rows (y 0 or 40).
void SplitPauseSetArrow(int32_t y) {
  MovieGroup* group = Group(FindNode(Movie(), kVolumeScene, 0));
  Child(group, 0)->y = float(double(y));
}

// The volume page: three rows, the edits from the volumes, its labels.
void SplitPauseSetUpVolume(Guest& g) {
  const uint32_t movie = Movie();
  InitList(g, 3);
  SplitPauseData* data = Data();
  data->music_edit = data->music_volume;
  data->effects_edit = data->effects_volume;
  Data()->defaults_chosen = 0;
  RestoreScreenNode(g, Movie(), -1, kVolumeScene);
  MovieGroup* labels = Group(FindNode(movie, kVolumeScene, 0));
  SetScreenNodeText(g, movie, Child(labels, 5), 2005);
  SetScreenNodeText(g, movie, Child(labels, 6), 2006);
  MovieGroup* choices = Group(FindNode(movie, kVolumeScene, 1));
  SetScreenNodeText(g, movie, Child(choices, 3), 4);
  SetScreenNodeText(g, movie, Child(choices, 4), 7);
  SplitPauseShowVolumes(g);
  SplitPauseShowVolumeBars();
}

// ---- The item list

// The kind's items' texts; children past them or past six hidden.
void SplitPauseShowItems(Guest& g) {
  const uint32_t movie = Movie();
  MovieGroup* group = Group(FindNode(movie, kItemScene, 0));
  for (int32_t i = 0; i < group->child_count; i++) {
    const int32_t id = ItemId(Data()->kind, uint32_t(i));
    const int32_t child = group->first_child + i;
    if (id != -1 && i < int32_t(kItemsPerKind)) {
      g.Call(sub_8211C3C8, movie, kItemScene, child, kItemString + id, 0u, 0u, 0u, 0u);  // UiMovie::SetText
    } else {
      FindNode(movie, kItemScene, child)->visible = 0;
    }
  }
}

// Enabled items yellow, the others white.
void SplitPauseColorItems(Guest& g) {
  const uint32_t movie = Movie();
  MovieGroup* group = Group(FindNode(movie, kItemScene, 0));
  for (int32_t i = 0; i < group->child_count; i++) {
    const bool enabled = g.Call(sub_822099B8, List(), i) != 0;  // MenuList::IsEnabled
    MovieNode* node = FindNode(movie, kItemScene, group->first_child + i);
    node->red = enabled ? 205 : 255;
    node->green = enabled ? 235 : 255;
    node->blue = enabled ? 67 : 255;
  }
}

// The list: the kind's items up to the first -1 (at most six), the kept
// selection.
void SplitPauseSetUpMain(Guest& g) {
  SplitPauseData* data = Data();
  data->item_count = int32_t(kItemsPerKind);
  for (uint32_t i = 0; i < kItemsPerKind; i++) {
    if (ItemId(data->kind, i) == -1) {
      data->item_count = int32_t(i);
      break;
    }
  }
  InitList(g, uint32_t(Data()->item_count));
  g.Call(sub_822099C8, List(), uint32_t(Data()->main_selection));  // MenuList::SetSelection
  SplitPauseShowItems(g);
}

// ---- Transitions (r3 the step's started word)

// 0: the movie run for ten calls.
bool SplitPauseRunTen(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    Data()->ticks = 0;
    *started = 1;
  }
  RunScreenMovie(g, movie);
  Data()->ticks = Data()->ticks + 1;
  return Data()->ticks >= 10;
}

// 1: the list set up and the open animation played to its end.
bool SplitPauseOpenMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kLiveScene, 1);
    Data()->main_selection = 0;
    SplitPauseSetUpMain(g);
    SplitPauseColorItems(g);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// The selected row's animation played and looped.
void LoopSelectedRow(Guest& g, uint32_t movie) {
  PlayAnimation(g, movie, kItemScene, int32_t(Selection(g)) + 1, 1);
  LoopAnimation(g, movie, kItemScene, int32_t(Selection(g)) + 1);
}

// 2: the menu's loop and the row's.
bool SplitPauseShowMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kLiveScene, 0);
    LoopAnimation(g, movie, kLiveScene, 0);
    LoopSelectedRow(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 3: the row's loop (back from the volume page).
bool SplitPauseBackToMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    LoopSelectedRow(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 4: the previous row's loop finished, the new one's looped.
bool SplitPauseMoveMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishAnimation(g, movie, kItemScene, int32_t(PreviousSelection(g)) + 1);
    LoopSelectedRow(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 5: the loops finished, the close animation played to its end.
bool SplitPauseCloseMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishAnimation(g, movie, kItemScene, int32_t(Selection(g)) + 1);
    FinishAnimation(g, movie, kLiveScene, 0);
    PlayAnimation(g, movie, kLiveScene, 2);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// 6: the selection kept, the volume page set up and opened.
bool SplitPauseOpenVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const uint32_t row = Selection(g);
    Data()->main_selection = int32_t(row);
    FinishAnimation(g, movie, kItemScene, int32_t(row) + 1);
    SplitPauseSetUpVolume(g);
    PlayAnimation(g, movie, kLiveScene, 3);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// 7: the volume page's first row looped.
bool SplitPauseShowVolumeRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kVolumeScene, 1);
    LoopLastAnimation(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 8: the previous row's loop finished (leaving the last item moves the arrow
// back and clears its choice), the new row's looped, and the arrows' named
// animations (19 up, 20 down) between the volume rows.
bool SplitPauseMoveVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const uint32_t previous = PreviousSelection(g);
    const uint32_t row = Selection(g);
    if (previous < 3) {
      FinishAnimation(g, movie, kVolumeScene, VolumeRowAnimation(previous));
    }
    if (previous == kLastRow) {
      if (row == kMusicRow) {
        SplitPauseSetArrow(0);
      } else if (row == kEffectsRow) {
        SplitPauseSetArrow(40);
      }
      Data()->defaults_chosen = 0;
    }
    if (row < 3) {
      PlayAnimation(g, movie, kVolumeScene, VolumeRowAnimation(row));
      LoopLastAnimation(g, movie);
    }
    UiMovieFinishNamed(g, MovieAt(movie), 19);
    UiMovieFinishNamed(g, MovieAt(movie), 20);
    if (previous != kLastRow && row != kLastRow) {
      const int32_t moved = int32_t(At<MenuList>(List())->unknown_24[0]);
      if (moved == 1 || moved == -1) {
        g.Call(sub_8211DC88, movie, moved == 1 ? 20 : 19, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
      }
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 9: the last item's choice swapped, or the volumes shown.
bool SplitPauseSetVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    if (Selection(g) == kLastRow) {
      const bool defaults = Data()->defaults_chosen == 1;
      FinishAnimation(g, movie, kVolumeScene, defaults ? 3 : 4);
      PlayAnimation(g, movie, kVolumeScene, defaults ? 4 : 3);
      LoopLastAnimation(g, movie);
    } else {
      MovieGroup* music = Group(FindNode(movie, kVolumeScene, 5));
      MovieGroup* effects = Group(FindNode(movie, kVolumeScene, 6));
      SplitPauseShowVolume(g, effects, Data()->effects_edit);
      SplitPauseShowVolume(g, music, Data()->music_edit);
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// 10: the row's loop finished, the page closed and the list set up again;
// once it ends the main page's row loop runs (the step word cleared here).
bool SplitPauseCloseVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const uint32_t row = Selection(g);
    if (row < 3) {
      FinishAnimation(g, movie, kVolumeScene, VolumeRowAnimation(row));
    }
    PlayAnimation(g, movie, kLiveScene, 4);
    SplitPauseSetUpMain(g);
    *started = 1;
  }
  if (RunScreenMovie(g, movie) == 0) {
    Go(g, kMainPage, kBackToMain, -1);
    Pages()->unknown_24 = 0;
  }
  return false;
}

// ---- Pages

// Page 0: a move animates the rows; back or action 152 resumes; accept runs
// the item.
uint32_t SplitPauseMainPage(Guest& g) {
  MenuListUpdate(g, At<MenuList>(List()));
  const uint32_t row = Selection(g);
  if (row != PreviousSelection(g)) {
    Go(g, kMainPage, kMoveMain, -1);
    PlaySound(g, kMoveSound);
  } else if (MenuListCancelled(g, At<MenuList>(List())) || MenuListStartPressed(g, At<MenuList>(List()))) {
    Data()->answer = 1;
    Go(g, kAnswerPage, kCloseMain, -1);
    PlaySound(g, kBackSound);
    return 0;
  }
  if (!MenuListAccepted(g, At<MenuList>(List()))) {
    return 0;
  }
  PlaySound(g, kAcceptSound);
  const uint32_t selection = Selection(g);
  SplitPauseData* data = Data();
  const uint32_t id = uint32_t(ItemId(data->kind, selection));
  // Items that end the race: the answer, then the confirm dialog's message.
  uint32_t answer = 0, message = 0;
  switch (id) {
    case 0:  // Resume.
      data->answer = 1;
      Go(g, kAnswerPage, kCloseMain, -1);
      return 0;
    case 1:
    case 3:
      return 0;
    case 2:  // The volume page.
      Go(g, kVolumePage, kOpenVolume, kShowVolumeRow);
      return 0;
    case 4:
      answer = data->second_player == 0 ? 4 : 5;
      message = 4;
      break;
    case 5:
      answer = 2, message = 1;
      break;
    case 6:
      answer = 3, message = 3;
      break;
    case 7:
      answer = 6, message = 2;
      break;
    case 8:
      answer = 7, message = 2;
      break;
    case 10:
      answer = 4, message = 5;
      break;
    default:  // 9 and past 10.
      data->answer = 0;
      return 0;
  }
  data->answer = answer;
  g.Call(sub_82216828, message, uint32_t(Data()->second_player), 0u, 0u, 0u, 0u, 0u, 0u);  // RaceDialog::Open
  Go(g, kConfirmPage, -1, -1);
  return 0;
}

void SetVolumes(Guest& g, int32_t effects, int32_t music) {
  g.Call(sub_821B80C8, uint32_t(int8_t(effects)));  // SoundOptions::SetEffectsVolume
  g.Call(sub_821B8198, uint32_t(int8_t(music)));    // SoundOptions::SetMusicVolume
}

// Page 1: a move animates the rows; left and right change the selected volume
// (played at once); accept on the last item keeps the edits or takes the
// defaults, elsewhere moves to it; back drops the edits.
uint32_t SplitPauseVolumePage(Guest& g) {
  MenuListUpdate(g, At<MenuList>(List()));
  if (At<MenuList>(List())->unknown_24[0] != 0) {
    Go(g, kVolumePage, kMoveVolume, -1);
    PlaySound(g, kMoveSound);
    return 0;
  }
  if (SplitPauseStepVolume(g)) {
    Go(g, kVolumePage, kSetVolume, -1);
    SetVolumes(g, Data()->effects_edit, Data()->music_edit);
    PlaySound(g, kMoveSound);
    return 0;
  }
  if (MenuListAccepted(g, At<MenuList>(List()))) {
    if (Selection(g) == kLastRow && Data()->defaults_chosen == 0) {
      SplitPauseData* data = Data();
      data->music_volume = data->music_edit;
      data->effects_volume = data->effects_edit;
      SplitPauseShowVolumeBars();
      Go(g, -1, kRunTen, kCloseVolume);
      SetVolumes(g, Data()->effects_volume, Data()->music_volume);
    } else if (Selection(g) == kLastRow && Data()->defaults_chosen == 1) {
      SplitPauseData* data = Data();
      data->music_edit = data->default_music;
      data->effects_edit = data->default_effects;
      SplitPauseShowVolumes(g);
      SetVolumes(g, Data()->effects_edit, Data()->music_edit);
    } else {
      g.Call(sub_822099C8, List(), kLastRow);  // MenuList::SetSelection
      Data()->defaults_chosen = 0;
      Go(g, kVolumePage, kMoveVolume, -1);
    }
    PlaySound(g, kAcceptSound);
    return 0;
  }
  if (MenuListCancelled(g, At<MenuList>(List()))) {
    SplitPauseData* data = Data();
    data->music_edit = data->music_volume;
    data->effects_edit = data->effects_volume;
    SplitPauseShowVolumes(g);
    Go(g, -1, kRunTen, kCloseVolume);
    SetVolumes(g, Data()->effects_volume, Data()->music_volume);
    PlaySound(g, kBackSound);
  }
  return 0;
}

// Page 2: the confirm dialog; yes closes the menu, no goes back to the list.
uint32_t SplitPauseConfirmPage(Guest& g) {
  const uint32_t answer = g.Call(sub_822162A8);  // RaceDialog::Update
  if (answer == 1) {
    Go(g, kAnswerPage, kCloseMain, -1);
  } else if (answer == 2) {
    Go(g, kMainPage, -1, -1);
  }
  return 0;
}

// The page's answer; 0 while a transition runs. A page past the table calls a
// word of the game's frame: not kept.
uint32_t SplitPauseUpdate(Guest& g) {
  switch (Pages()->page) {
    case kMainPage:
      return SplitPauseMainPage(g);
    case kVolumePage:
      return SplitPauseVolumePage(g);
    case kConfirmPage:
      return SplitPauseConfirmPage(g);
    case kAnswerPage:
      return SplitPauseAnswerPage();
  }
  return 0;
}

bool RunStep(Guest& g, int32_t step, u32_be* started) {
  switch (step) {
    case kRunTen:
      return SplitPauseRunTen(g, started);
    case kOpenMain:
      return SplitPauseOpenMain(g, started);
    case kShowMain:
      return SplitPauseShowMain(g, started);
    case kBackToMain:
      return SplitPauseBackToMain(g, started);
    case kMoveMain:
      return SplitPauseMoveMain(g, started);
    case kCloseMain:
      return SplitPauseCloseMain(g, started);
    case kOpenVolume:
      return SplitPauseOpenVolume(g, started);
    case kShowVolumeRow:
      return SplitPauseShowVolumeRow(g, started);
    case kMoveVolume:
      return SplitPauseMoveVolume(g, started);
    case kSetVolume:
      return SplitPauseSetVolume(g, started);
    case kCloseVolume:
      return SplitPauseCloseVolume(g, started);
  }
  return false;  // Past the table (the game calls a word of its frame).
}

// The running transition, or the movie; the confirm dialog over page 2.
void SplitPauseDraw(Guest& g, SplitPauseMenu* menu) {
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == -1) {
    RunScreenMovie(g, menu->movie);
  } else if (step < 0) {
    g.Call(sub_822097D0, pages, 1u);  // ScreenPages::Finish
  } else {
    const bool done = RunStep(g, step, &pages->unknown_24);
    g.Call(sub_822097D0, Global(kSplitPausePages), done ? 1u : 0u);
  }
  if (Pages()->page == kConfirmPage) {
    g.Call(sub_82216C00);  // RaceDialog::Draw
  }
}

// r4 the player who paused, r5 the pause's kind.
void SplitPauseOpen(Guest& g, SplitPauseMenu* menu, uint32_t player, uint32_t kind) {
  menu->movie = *At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kPauseMovie));
  g.Call(sub_8211AD78, uint32_t(menu->movie));  // UiMovie::ResetPose
  MoviePicture* first = reinterpret_cast<MoviePicture*>(FindNode(menu->movie, kLiveScene, 3));
  MoviePicture* second = reinterpret_cast<MoviePicture*>(FindNode(menu->movie, kLiveScene, 5));
  second->texture_entry = player;
  first->texture_entry = player;
  const uint32_t second_player = player != 0 ? 1 : 0;
  At<MenuList>(List())->unknown_60 = second_player;
  Data()->second_player = second_player;
  Data()->kind = kind;
  Go(g, kMainPage, kOpenMain, kShowMain);
  PlaySound(g, kOpenSound);
  SplitPauseLoadVolumes();
}

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_SPLIT_PAUSE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!game::On()) {                   \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// The transitions: r3 the step's started word; r3 = 1 when done.
extern "C" REX_FUNC(sub_8220DCC0) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DCC0)
  ctx.r3.u64 = game::SplitPauseRunTen(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220EE20) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EE20)
  ctx.r3.u64 = game::SplitPauseOpenMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220DD48) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DD48)
  ctx.r3.u64 = game::SplitPauseShowMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220DE10) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DE10)
  ctx.r3.u64 = game::SplitPauseBackToMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220DF60) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DF60)
  ctx.r3.u64 = game::SplitPauseMoveMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220DEA8) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DEA8)
  ctx.r3.u64 = game::SplitPauseCloseMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220F260) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220F260)
  ctx.r3.u64 = game::SplitPauseOpenVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220E010) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E010)
  ctx.r3.u64 = game::SplitPauseShowVolumeRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220E6C8) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E6C8)
  ctx.r3.u64 = game::SplitPauseMoveVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220E890) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E890)
  ctx.r3.u64 = game::SplitPauseSetVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220EEC0) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EEC0)
  ctx.r3.u64 = game::SplitPauseCloseVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// The pages: r3 the answer (0 none).
extern "C" REX_FUNC(sub_8220DA80) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DA80)
  ctx.r3.u64 = game::SplitPauseMainPage(g);
}

extern "C" REX_FUNC(sub_8220EBE0) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EBE0)
  ctx.r3.u64 = game::SplitPauseVolumePage(g);
}

extern "C" REX_FUNC(sub_8220DC68) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220DC68)
  ctx.r3.u64 = game::SplitPauseConfirmPage(g);
}

extern "C" REX_FUNC(sub_8220E698) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E698)
  ctx.r3.u64 = game::SplitPauseAnswerPage();
}

// Update: r3 the page's answer. Draw and Open: r3 the menu (Open: r4 the
// player who paused, r5 the pause's kind).
extern "C" REX_FUNC(sub_8220F1E0) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220F1E0)
  ctx.r3.u64 = game::SplitPauseUpdate(g);
}

extern "C" REX_FUNC(sub_8220F318) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220F318)
  game::SplitPauseDraw(g, At<game::SplitPauseMenu>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8220F118) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220F118)
  game::SplitPauseOpen(g, At<game::SplitPauseMenu>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// The helpers: no arguments unless noted.
extern "C" REX_FUNC(sub_8220E540) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E540)
  game::SplitPauseLoadVolumes();
}

extern "C" REX_FUNC(sub_8220E5A8) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E5A8)
  game::SplitPauseSaveVolumes();
}

// r3 the volume node, r4 the volume.
extern "C" REX_FUNC(sub_8220E330) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E330)
  game::SplitPauseShowVolume(g, At<game::MovieGroup>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" REX_FUNC(sub_8220E3A8) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E3A8)
  game::SplitPauseShowVolumes(g);
}

extern "C" REX_FUNC(sub_8220EB68) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EB68)
  game::SplitPauseShowVolumeBars();
}

// r3 = 1 when something changed.
extern "C" REX_FUNC(sub_8220E1C0) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E1C0)
  ctx.r3.u64 = game::SplitPauseStepVolume(g) ? 1 : 0;
}

// r3 the arrow's y.
extern "C" REX_FUNC(sub_8220E158) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E158)
  game::SplitPauseSetArrow(ctx.r3.s32);
}

// r3 the group child (-1 none), r4 the node.
extern "C" REX_FUNC(sub_8220E470) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E470)
  game::RestoreScreenNode(g, game::Movie(), ctx.r3.s32, ctx.r4.s32);
}

extern "C" REX_FUNC(sub_8220EFD8) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EFD8)
  game::SplitPauseSetUpVolume(g);
}

extern "C" REX_FUNC(sub_8220E098) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E098)
  game::SplitPauseShowItems(g);
}

extern "C" REX_FUNC(sub_8220EA58) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220EA58)
  game::SplitPauseColorItems(g);
}

extern "C" REX_FUNC(sub_8220E988) {
  SBX_SPLIT_PAUSE_FALLBACK(sub_8220E988)
  game::SplitPauseSetUpMain(g);
}
