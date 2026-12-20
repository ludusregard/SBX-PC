// The session room (Type12Screen7, UI movie 39): the private match's and the
// host's settings, the private sessions' list, the waiting room of the host
// and the guest, the online waits, the race's set-up and the messages to the
// other console; the machine, its pages, transitions and panels.

#include "base/float_convert.h"
#include "game/car_registry.h"
#include "hooks/online_cars.h"
#include "game/c_runtime.h"
#include "game/menu.h"
#include "game/menu_sounds.h"
#include "game/online_screens.h"

#include "game/car_makers.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/career.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/network.h"
#include "game/online_mode.h"
#include "game/race_overlays.h"
#include "game/save_data.h"
#include "game/system_events.h"
#include "game/race_setup.h"
#include "game/system_library.h"
#include "game/threads.h"
#include "game/tuning_pages.h"
#include "game/type12_screens.h"
#include "game/race_screens.h"
#include "game/sound_layer.h"
#include "game/ui_movie_text.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "online/sockets.h"
#include "renderer/buffers.h"

namespace game {
namespace {

using guest::At;
using guest::Guest;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

constexpr uint32_t kMovie = kSessionRoomMovie;

ScreenPages* Pages() { return At<ScreenPages>(Global(kSessionRoomPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(kSessionRoomCursor)); }

// Messages.
constexpr uint32_t kMessageClose = 4;
constexpr uint32_t kMessageToMenu = 6;
constexpr uint32_t kMessageRematch = 12;

// Machine states.
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateDormant = 9;
constexpr uint32_t kStateLeaveA = 14;
constexpr uint32_t kStateLeaveC = 11;
constexpr uint32_t kStateLeaveB = 15;

constexpr uint32_t kStageBack = 8;  // The garage stage's word the closing step clears.

// Message 44's transition and page.
constexpr int32_t kStepRematch = 28;
constexpr int32_t kPageRematch = 19;
constexpr int32_t kLastRow = 3;

}  // namespace

// SessionRoom::Create (sub_82266620): the pages, the cursor and the pair.
void SessionRoomCreate(Guest& g, SessionRoomScreen* screen) {
  screen->base.movie_loaded = 0;
  Global(kSessionRoomPages) = AllocPages(g, sizeof(ScreenPages));
  Global(kSessionRoomCursor) = AllocPages(g, sizeof(MenuCursor));
  Global(kSessionRoomPair) = AllocPages(g, 8);
  ScreenPages* pages = Pages();
  pages->pending = kNoPage;
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->unknown_24 = 0;
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = kLastRow;
  cursor->wraps = 1;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  u32_be* pair = At<u32_be>(Global(kSessionRoomPair));
  pair[0] = 0;
  pair[1] = 0;
  screen->back_to_lobby = 0;
  screen->row_count = 0;
  screen->cursor_scene = 0;
  screen->cursor_node = 0;
  screen->cursor_child = 0;
  screen->row_animations = 0;
  screen->down_animation = 0;
  screen->up_animation = 0;
  screen->unknown_9640 = 0;
  screen->pages_active = 1;
  screen->unknown_9648 = 0;
  screen->accept_open = 1;
  for (u32_be& word : screen->settings) {
    word = 0;
  }
  screen->toggle = 0;
  screen->session_count = 0;
  screen->unknown_9712 = 0;
  screen->unknown_9708 = 0;
  screen->unknown_9716 = 0;
  screen->intro_ended = 1;
  screen->base.unknown_9624 = 0;
  screen->base.unknown_9628 = 0;
  screen->base.unknown_9636 = 0;
  screen->unknown_9728 = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? kStateOpen : kStateDormant;
}

// SessionRoom::Destroy (sub_822667D0): the next state by the leave
// requests, the blocks freed.
void SessionRoomDestroy(Guest& g, SessionRoomScreen* screen) {
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = kStateLeaveA;
  } else if (screen->base.unknown_9628 == 1) {
    screen->base.machine.state = kStateLeaveC;
  } else if (screen->base.unknown_9632 == 1) {
    screen->base.machine.state = kStateLeaveB;
  }
  FreePages(g, Global(kSessionRoomPages));
  FreePages(g, Global(kSessionRoomCursor));
  FreePages(g, Global(kSessionRoomPair));
  Global(kSessionRoomPages) = 0;
  Global(kSessionRoomCursor) = 0;
  Global(kSessionRoomPair) = 0;
}

// SessionRoom::WaitForMovie (sub_82266878)
void SessionRoomWaitForMovie(SessionRoomScreen* screen) {
  online::WaitForMovie(&screen->base, kMovie);
}

// SessionRoom::Open (sub_822668D0, the dormant state's message 13)
void SessionRoomOpen(SessionRoomScreen* screen) {
  if (screen->base.movie_loaded == 0) {
    screen->base.machine.state = kStateOpen;
    return;
  }
  ShowPage(Pages(), 0);
  screen->base.machine.state = kStateStart;
}

// SessionRoom::FinishMovie (sub_82267018, message 27)
void SessionRoomFinishMovie(Guest& g) { UiMovieFinishAll(g, FindMovie(kMovie)); }

// SessionRoom::Closed (sub_82267058, state 8's message 3): back to the
// online menu, or a rematch.
void SessionRoomClosed(SessionRoomScreen* screen, MessageDispatcher* dispatcher) {
  uint32_t message;
  if (screen->back_to_lobby == 0) {
    Global(Type12Words::kRematchAsked) = 1;
    message = kMessageRematch;
  } else {
    *At<u32_be>(Global(Type12Words::kGarageStage) + kStageBack) = 0;
    message = kMessageToMenu;
  }
  QueueMessage(dispatcher, message);
  screen->base.machine.state = kStateDormant;
}

// SessionRoom::Leave (sub_822670E0): the movie finished and deleted.
void SessionRoomLeave(Guest& g, SessionRoomScreen* screen, MessageDispatcher* dispatcher) {
  online::LeaveScreen(g, &screen->base, kMovie, dispatcher, kMessageClose);
}

// SessionRoom::OnRematch (sub_822661F0, message 44): past the first two
// pages, to the rematch page.
void SessionRoomOnRematch(SessionRoomScreen* screen) {
  ScreenPages* pages = Pages();
  if (uint32_t(pages->page) >= 2) {
    StartTransition(pages, kStepRematch, kNoPage, kPageRematch);
  }
  screen->pages_active = 1;
}


// ---- The list cursor and the frame's buttons

namespace {

constexpr uint32_t kLobbyMovie = kSessionRoomMovie;
// Set: the frame's picture 11 shows texture 1 ([it], writable).
constexpr uint32_t kLobbyHostFlag = 0x8280F118;

UiMovie* LobbyMovie() { return FindMovie(kLobbyMovie); }
MenuCursor* LobbyCursor() { return At<MenuCursor>(*At<u32_be>(kSessionRoomCursor)); }

void ShowRoomNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieShowNode(movie, scene, child);  // UiMovie::ShowNode
}
void HideRoomNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieHideNode(movie, scene, child);  // UiMovie::HideNode
}
void SetRoomNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, child, entry);  // UiMovie::SetNodeTexture
}

// sub_8226DC48: the row after `row`, `first` past the last (`count` rows).
int32_t NextRow(int32_t count, int32_t first, int32_t row) {
  return row == count - 1 ? first : row + 1;
}

// sub_8226DC60: the row before `row`, the last before `first`.
int32_t PreviousRow(int32_t count, int32_t first, int32_t row) {
  return first == row ? count - 1 : row - 1;
}

// sub_8226DC80: a session kind's string (kind 6: 421 for variant 1, else
// 417). The original's table sits below the stack pointer, where kinds past
// it read (only 0 to 6 are made); `below_stack` is that table's address.
uint32_t KindString(int32_t kind, int32_t variant, uint32_t below_stack) {
  constexpr uint32_t kStrings[6] = {396, 397, 398, 399, 402, 403};
  if (kind == 6) {
    return variant == 1 ? 421 : 417;
  }
  u32_be* table = At<u32_be>(below_stack);
  for (int i = 0; i < 6; i++) {
    table[i] = kStrings[i];
  }
  return *At<u32_be>(below_stack + uint32_t(kind) * 4);
}

// sub_8226DD00: the cursor's animations finished (with `previous`, the
// previous row's too).
void FinishCursorAnimations(Guest& g, SessionRoomScreen* lobby, bool previous) {
  UiMovie* movie = LobbyMovie();
  FinishNamed(g, movie, lobby->up_animation);
  FinishNamed(g, movie, lobby->down_animation);
  if (previous) {
    FinishNamed(g, movie, lobby->row_animations + LobbyCursor()->previous_row);
  }
}

// sub_8226DD78: the cursor's move shown: a wrap to either end puts its
// picture at the row at once, else the up or down animation plays.
// `wrap_up` also takes a move up from the last row as a wrap.
void ShowCursorMove(Guest& g, SessionRoomScreen* lobby, bool wrap_up) {
  UiMovie* movie = LobbyMovie();
  const MenuCursor* cursor = LobbyCursor();
  const uint32_t last = lobby->row_count - 1;
  auto place = [&]() {
    MovieGroup* node =
        reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, lobby->cursor_scene, lobby->cursor_node));
    const int32_t row = LobbyCursor()->row;
    Child(node, lobby->cursor_child)->y = float(row * 40);
  };
  if (cursor->moved == -1) {
    if (last == uint32_t(int32_t(cursor->previous_row)) && cursor->row == 0) {
      place();
    } else if (wrap_up && last == uint32_t(int32_t(cursor->previous_row))) {
      place();
    } else {
      PlayNamed(g, movie, lobby->up_animation);
    }
  } else if (cursor->moved == 1) {
    if (cursor->previous_row == 0 && last == uint32_t(int32_t(cursor->row))) {
      place();
    } else {
      PlayNamed(g, movie, lobby->down_animation);
    }
  }
}

// sub_8226DED8: the frame's picture 11 by the host flag.
void ShowHostPicture(Guest& g) {
  SetRoomNodeTexture(g, LobbyMovie(), -1, 11, *At<u32_be>(kLobbyHostFlag) != 0 ? 1 : 0);
}

// The frame's buttons (scene 1): sub_8226DF38 one button, sub_8226DFE0 and
// sub_8226E0B0 two (pictures 1 or 2 and 8 on the second), sub_8226E180 three.
void ShowOneButton(Guest& g) {
  UiMovie* movie = LobbyMovie();
  ShowRoomNode(g, movie, 1, 0);
  HideRoomNode(g, movie, 1, 1);
  HideRoomNode(g, movie, 1, 2);
  HideRoomNode(g, movie, 1, 10);
  SetRoomNodeTexture(g, movie, 1, 4, 0);
  SetRoomNodeTexture(g, movie, 1, 5, 0);
}

void ShowTwoButtons(Guest& g, uint32_t second_a, uint32_t second_b) {
  UiMovie* movie = LobbyMovie();
  ShowRoomNode(g, movie, 1, 0);
  ShowRoomNode(g, movie, 1, 1);
  HideRoomNode(g, movie, 1, 2);
  HideRoomNode(g, movie, 1, 10);
  SetRoomNodeTexture(g, movie, 1, 4, 0);
  SetRoomNodeTexture(g, movie, 1, 5, 0);
  SetRoomNodeTexture(g, movie, 1, 6, second_a);
  SetRoomNodeTexture(g, movie, 1, 7, second_b);
}

void ShowThreeButtons(Guest& g) {
  UiMovie* movie = LobbyMovie();
  ShowRoomNode(g, movie, 1, 0);
  ShowRoomNode(g, movie, 1, 1);
  ShowRoomNode(g, movie, 1, 2);
  HideRoomNode(g, movie, 1, 10);
  SetRoomNodeTexture(g, movie, 1, 4, 0);
  SetRoomNodeTexture(g, movie, 1, 5, 0);
  SetRoomNodeTexture(g, movie, 1, 6, 1);
  SetRoomNodeTexture(g, movie, 1, 7, 1);
  SetRoomNodeTexture(g, movie, 1, 8, 2);
  SetRoomNodeTexture(g, movie, 1, 9, 8);
}

}  // namespace

// ---- The room's panels and help lines

using namespace online;


namespace {

using guest::AddressOf;
using guest::StackFrame;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

// .rdata: the fades' passes, the help's scroll and the session panel's
// heights (ranked or private).
constexpr int32_t kFadeInPasses = 5;      // 0x82001BE4
constexpr int32_t kFadeOutPasses = 15;    // 0x82001BE8
constexpr double kHelpScrollSpeed = 1.0;  // 0x82000A20
constexpr uint32_t kHelpScrollDelay = 300;
constexpr float kRankedPanelTop = 288.0f;     // 0x82011584
constexpr float kRankedPanelBottom = 292.0f;  // 0x82011580
constexpr float kPrivatePanelTop = 248.0f;    // 0x8201157C
constexpr float kPrivatePanelBottom = 252.0f; // 0x82011578

// The match kind (Type12Words) and the online layer's words the room reads.
uint32_t MatchMenuRow() { return Word(Type12Words::kMenuRow); }
bool PrivateMatch() { return Word(Type12Words::kPrivateMatch) != 0; }
// The session's settings (Xbox Live: its properties and contexts).
constexpr uint32_t kGameMode = 0x826B6D44;  // context 2
constexpr uint32_t kRaceCount = 0x826B6D48;  // property 0x1000000A
constexpr uint32_t kVoiceOn = 0x826B6DA4;
// The joiner's peer record and the car it sent (its +12 the car's id).
constexpr uint32_t kJoinerReady = 0x826B65D8;  // A byte: the joiner is ready.
constexpr uint32_t kJoinerCar = 0x826B65E8;
// The session search's row properties.
constexpr uint32_t kRowRegion = 0x10000002;
constexpr uint32_t kRowRaceCount = 0x1000000A;
constexpr uint32_t kRowPoints = 0x20000008;
constexpr uint32_t kRowWins = 0x20000004;
constexpr uint32_t kRowRaces = 0x20000005;

// The highest figures shown.
constexpr uint32_t kMaxPoints = 9999999;
constexpr uint32_t kMaxCount = 9999;

UiMovie* RoomMovie() { return FindMovie(kSessionRoomMovie); }
MenuCursor* RoomCursor() { return At<MenuCursor>(Word(kSessionRoomCursor)); }

bool NamedActive(Guest& g, UiMovie* movie, int32_t named) {
  return UiMovieIsNamedActive(movie, named) != 0;  // UiMovie::IsNamedActive
}
void PlayAndLoop(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}
void ClearText(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieClearText(g, movie, scene, node);
}
void ClearNodeText(Guest& g, UiMovie* movie, MovieNode* node) {
  UiMovieClearNodeText(g, movie, node);
}
void SetNodeCharText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t text) {
  UiMovieSetNodeCharText(g, movie, node, text);
}
void ResetNodeFields(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieResetNodeFields(movie, scene, node);  // UiMovie::ResetNodeFields
}
MovieGroup* Group(UiMovie* movie, int32_t scene, int32_t node) {
  return reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, scene, node));
}
float RowY(int32_t row) { return float(int32_t(uint32_t(row) * 40)); }

// The help line (scene 2's text), `string` set first when not 0, scrolled
// from its start.
void ScrollHelp(Guest& g, UiMovie* movie) {
  UiMovieRestartTextScroll(g, movie, 2, 0);
  UiMovieSetTextScroll(g, movie, 2, 0, kHelpScrollDelay, float(kHelpScrollSpeed));
  UiMovieScrollText(g, movie, 2, 0, 1u);
}
void Help(Guest& g, UiMovie* movie, uint32_t string) {
  if (string != 0) {
    online::SetText(g, movie, 2, 0, string);
  }
  ScrollHelp(g, movie);
}

// The list's cursor picture placed on the row at once.
void PlaceCursor(SessionRoomScreen* room, UiMovie* movie) {
  MovieGroup* node = Group(movie, room->cursor_scene, room->cursor_node);
  const int32_t row = RoomCursor()->row;
  Child(node, room->cursor_child)->y = RowY(row);
}

// The settings' tabs' colors: gray, or lit (scene 8's group 1, children 5 to
// 9).
struct Rgb {
  int32_t red, green, blue;
};
constexpr Rgb kGray = {179, 179, 179};
constexpr Rgb kLit = {205, 235, 67};
void TabColor(UiMovie* movie, uint32_t child, Rgb color) {
  online::SetNodeRgb(Child(Group(movie, 8, 1), child), color.red, color.green, color.blue);
}

// The row animations finished, `count` of them.
void FinishRows(Guest& g, SessionRoomScreen* room, UiMovie* movie, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    FinishNamed(g, movie, room->row_animations + int32_t(i));
  }
}
// The cursor's row animation (the host's last row by its toggle) played and
// looped.
void PlayHostRow(Guest& g, SessionRoomScreen* room, UiMovie* movie) {
  if (RoomCursor()->row == 2) {
    PlayNamed(g, movie, room->row_animations + int32_t(room->toggle) + 2);
    LoopNamed(movie, room->row_animations + int32_t(room->toggle) + RoomCursor()->row);
  } else {
    PlayNamed(g, movie, room->row_animations + RoomCursor()->row);
    LoopNamed(movie, room->row_animations + RoomCursor()->row);
  }
}
// The list's cursor moved: at the last row placed, else the move shown.
void ShowRowMove(Guest& g, SessionRoomScreen* room, UiMovie* movie, bool wrap_up) {
  if (room->row_count - 1 == uint32_t(int32_t(RoomCursor()->row))) {
    PlaceCursor(room, movie);
  } else {
    ShowCursorMove(g, room, wrap_up);
  }
}

// The host's "ready" banner animations (234 then 235 backwards).
void PlayReadyBanner(Guest& g, UiMovie* movie) {
  PlayNamed(g, movie, 234);
  FinishNamed(g, movie, 234);
  PlayNamed(g, movie, 235, 1, 1);
  FinishNamed(g, movie, 235);
}

bool FadeEnded(Guest& g, UiMovie* movie) {
  RunUiMovie(g, movie);
  return FadesDone();
}

// The session kind's and on / off strings (KindString, sub_8226DCE0), each
// from its table below the caller's stack pointer as the original keeps it.
uint32_t KindName(Guest& g, int32_t kind, int32_t variant) {
  return KindString(kind, variant, g.ctx.r1.u32 - 32);
}
uint32_t OnOffPicture(Guest& g, uint32_t value) {
  u32_be* table = At<u32_be>(g.ctx.r1.u32 - 16);
  table[0] = 1;
  table[1] = 0;
  return *At<u32_be>(g.ctx.r1.u32 - 16 + (value << 2));
}

// A signed-in slot's word, name and online id in a player record (the slot
// indexes as the game's 32-bit addresses do).
uint32_t SlotWord(const u32_be (&words)[4], uint32_t slot) {
  return *guest::Element<u32_be>(AddressOf(words), slot);
}
uint32_t SlotName(const NetPlayers* record, uint32_t slot) {
  return AddressOf(record->names) + slot * uint32_t(sizeof(record->names[0]));
}
uint64_t SlotId(const NetPlayers* record, uint32_t slot) {
  return *guest::Element<guest::be<uint64_t>>(AddressOf(record->user_ids), slot);
}

// A player's card's nodes (scene 8): the group, the region's flag group,
// the ready picture and the car's three texts.
struct CardNodes {
  int32_t group, flag, ready, car_text;
};
constexpr CardNodes kHostCard = {12, 11, 10, 24};
constexpr CardNodes kGuestCard = {19, 18, 17, 43};

}  // namespace

// A player's card (SessionRoom::ShowHostCard sub_82269538, ShowGuestCard
// sub_8226C500): `local` this console's signed-in player, else the other
// (`other`: its peer record), shown when `shown`, else cleared: the region's
// flag, ready or not, the profile name, the points (9,999,999 at most), the
// average per race, the wins and races (9,999 at most) and the car's maker,
// class and name. Xbox Live: the name's wide to multibyte conversion.
void SessionRoomShowCard(Guest& g, const CardNodes& nodes, uint32_t other, int32_t local, int32_t shown) {
  constexpr uint32_t kFrame = 816;
  constexpr uint32_t kRecordAt = 96;
  constexpr uint32_t kNameAt = 480;
  constexpr uint32_t kNameBytes = 256;
  StackFrame frame(g.ctx, kFrame);
  UiMovie* movie = RoomMovie();
  MovieGroup* card = Group(movie, 8, nodes.group);
  game::crt::FillMemory(frame.Local(kRecordAt), 0u, uint32_t(sizeof(NetPlayers)));  // memset
  online_mode::SetNodeText(g, movie, Child(card, 10), 317);
  online_mode::SetNodeText(g, movie, Child(card, 11), 318);
  online_mode::SetNodeText(g, movie, Child(card, 12), 319);
  if (shown != 1) {
    MovieGroup* flag = Group(movie, 8, nodes.flag);
    const uint32_t picture = LeaderboardCarLogo(-1);
    reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = picture;
    online::SetNodeTexture(g, movie, 8, nodes.ready, 1);
    for (uint32_t child : {3u, 7u, 8u, 9u, 10u, 11u, 12u}) {
      ClearNodeText(g, movie, Child(card, child));
    }
    for (int32_t i = 0; i < 3; i++) {
      ClearText(g, movie, 8, nodes.car_text + i);
    }
    return;
  }
  NetPlayers* record = At<NetPlayers>(frame.Local(kRecordAt));
  uint32_t car;
  uint32_t slot;
  bool ready;
  if (local == 1) {
    renderer::Memcpy(g, AddressOf(record), NetPlayers::kAddress, uint32_t(sizeof(NetPlayers)));  // memcpy
    car = *At<u32_be>(Word(Type12Words::kGarageStage) + 844);
    slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
    ready = SlotWord(record->talk_privileges, slot) == 1;
  } else {
    renderer::Memcpy(g, AddressOf(record), other, uint32_t(sizeof(NetPlayers)));  // memcpy
    slot = 0;
    ready = *At<uint8_t>(kJoinerReady) == 1;
    car = *At<u32_be>(kJoinerCar + 12);
  }
  MovieGroup* flag = Group(movie, 8, nodes.flag);
  const uint32_t picture = LeaderboardCarLogo(int32_t(SlotWord(record->regions, slot)));
  reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = picture;
  online::SetNodeTexture(g, movie, 8, nodes.ready, ready ? 0 : 1);
  game::xapi::WideCharToMultiByte(g, 0u, SlotName(record, slot), -1, frame.Local(kNameAt), kNameBytes,
                                  nullptr);  // WideCharToMultiByte
  SetNodeCharText(g, movie, Child(card, 3), frame.Local(kNameAt));
  const uint32_t points = SlotWord(record->unknown_332, slot);
  uint32_t races = SlotWord(record->unknown_348, slot);
  const uint32_t points_shown = points > kMaxPoints ? kMaxPoints : points;
  const uint32_t average = races != 0 ? points / races : 0;
  uint32_t wins = SlotWord(record->unknown_364, slot);
  if (wins > kMaxCount) {
    wins = kMaxCount;
  }
  if (races > kMaxCount) {
    races = kMaxCount;
  }
  online_mode::SetNodeText(g, movie, Child(card, 7), 8, points_shown);
  online_mode::SetNodeText(g, movie, Child(card, 8), 8, average);
  online_mode::SetNodeText(g, movie, Child(card, 9), 325, wins, races);
  // A car this PC doesn't have shows no name (the original: ids past 71).
  if (!IsCarId(int32_t(car))) {
    for (int32_t i = 0; i < 3; i++) {
      ClearText(g, movie, 8, nodes.car_text + i);
    }
    return;
  }
  online::SetText(g, movie, 8, nodes.car_text, CarString(CarText::kMaker, int32_t(uint32_t(car))));
  online::SetText(g, movie, 8, nodes.car_text + 1, CarString(CarText::kClass, int32_t(uint32_t(car))));
  online::SetText(g, movie, 8, nodes.car_text + 2, CarString(CarText::kName, int32_t(uint32_t(car))));
}

void SessionRoomShowHostCard(Guest& g, int32_t local, int32_t shown) {
  constexpr uint32_t kJoinerPeerRecord = 0x826B6DD8;
  SessionRoomShowCard(g, kHostCard, kJoinerPeerRecord, local, shown);
}

// The guest's card shows the first linked console (the peer list's first;
// the original asserts it has one).
void SessionRoomShowGuestCard(Guest& g, int32_t local, int32_t shown) {
  const PeerList* peers = At<PeerList>(PeerList::kAddress);
  SessionRoomShowCard(g, kGuestCard, peers->first.address, local, shown);
}

// SessionRoom::ShowRules (sub_82269438): the session's game mode, race
// count and (ranked only) voice setting.
void SessionRoomShowRules(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RoomMovie();
  online::SetText(g, movie, 8, 6, KindName(g, int32_t(Word(kGameMode)), 1));
  online::SetTextWith(g, movie, 8, 7, 8, LeaderboardKindOf(Word(kRaceCount)) + 1);
  if (Word(OnlineWords::kRanked) == 1) {
    online::ShowNode(g, movie, 8, 5);
    online::SetText(g, movie, 8, 9, OnOffPicture(g, Word(kVoiceOn)));
  } else {
    online::HideNode(g, movie, 8, 5);
    ClearText(g, movie, 8, 9);
  }
}

// SessionRoom::ShowSessions (sub_82269138): the private sessions' seven
// rows from `first` (scene 7's 8 to 14): each found one's region flag and
// host name, the rest hidden.
void SessionRoomShowSessions(Guest& g, SessionRoomScreen* room, int32_t first) {
  constexpr uint32_t kRowsShown = 7;
  constexpr uint32_t kNameCopyAt = 96;
  constexpr uint32_t kNameAt = 112;
  constexpr uint32_t kNameBytes = 16;
  StackFrame frame(g.ctx, 208);
  UiMovie* movie = RoomMovie();
  for (uint32_t i = 0; i < kRowsShown; i++) {
    const int32_t index = first + int32_t(i);
    const int32_t node_id = 8 + int32_t(i);
    MovieGroup* row = Group(movie, 7, node_id);
    if (room->session_count > index) {
      online::ShowNode(g, movie, 7, node_id);
      MovieGroup* flag = reinterpret_cast<MovieGroup*>(Child(row, 1));
      const uint32_t picture = LeaderboardCarLogo(int32_t(LeaderboardRowWord(uint32_t(index), kRowRegion)));
      reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = picture;
      LeaderboardRowIds(At<uint8_t>(frame.Local(kNameAt)), uint32_t(index));
      renderer::Memcpy(g, frame.Local(kNameCopyAt), frame.Local(kNameAt), kNameBytes);  // memcpy
      SetNodeCharText(g, movie, Child(row, 0), frame.Local(kNameCopyAt));
    } else {
      online::HideNode(g, movie, 7, node_id);
      ClearNodeText(g, movie, Child(row, 0));
    }
  }
}

// SessionRoom::ShowSession (sub_82269248): the picked session's host: name,
// region flag, points, average, wins and races, its game mode and race count.
void SessionRoomShowSession(Guest& g, SessionRoomScreen* room, uint32_t index) {
  constexpr uint32_t kNameCopyAt = 96;
  constexpr uint32_t kNameAt = 112;
  constexpr uint32_t kNameBytes = 16;
  (void)room;
  StackFrame frame(g.ctx, 208);
  UiMovie* movie = RoomMovie();
  MovieGroup* card = Group(movie, 7, 4);
  LeaderboardRowIds(At<uint8_t>(frame.Local(kNameAt)), index);
  renderer::Memcpy(g, frame.Local(kNameCopyAt), frame.Local(kNameAt), kNameBytes);  // memcpy
  SetNodeCharText(g, movie, Child(card, 3), frame.Local(kNameCopyAt));
  MovieGroup* flag = Group(movie, 7, 0);
  const uint32_t picture = LeaderboardCarLogo(int32_t(LeaderboardRowWord(index, kRowRegion)));
  reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = picture;
  const uint32_t points = uint32_t(LeaderboardRowLow(index, kRowPoints));
  const uint32_t races = uint32_t(LeaderboardRowLow(index, kRowRaces));
  const uint32_t points_shown = points > kMaxPoints ? kMaxPoints : points;
  const uint32_t average = races != 0 ? points / races : 0;
  const int32_t wins = LeaderboardRowLow(index, kRowWins) > int32_t(kMaxCount)
                           ? int32_t(kMaxCount)
                           : LeaderboardRowLow(index, kRowWins);
  const uint32_t races_shown = races > kMaxCount ? kMaxCount : races;
  online_mode::SetNodeText(g, movie, Child(card, 7), 8, points_shown);
  online_mode::SetNodeText(g, movie, Child(card, 8), 8, average);
  online_mode::SetNodeText(g, movie, Child(card, 9), 325, uint32_t(wins), races_shown);
  online::SetText(g, movie, 7, 17, KindName(g, int32_t(LeaderboardRowColumn2(index)), 1));
  online::SetTextWith(g, movie, 7, 18, 8, LeaderboardKindOf(LeaderboardRowWord(index, kRowRaceCount)) + 1);
}

// SessionRoom::ShowPrivateSetting and ShowHostSetting (sub_82269938,
// sub_82269AB8): a setting's row (0 to 2) in the row group's texts, its value
// `value` and its previous `before` (the two children of the row).
void SessionRoomShowPrivateSetting(Guest& g, SessionRoomScreen* room, uint32_t row, int32_t value,
                                   int32_t before) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  MovieGroup* rows = Group(movie, 2, room->cursor_scene);
  if (row == 0) {
    online_mode::SetNodeText(g, movie, Child(rows, 13), uint32_t(before + 417));
    online_mode::SetNodeText(g, movie, Child(rows, 16), uint32_t(value + 417));
  } else if (row == 1) {
    online_mode::SetNodeText(g, movie, Child(rows, 19), KindName(g, before, 0));
    online_mode::SetNodeText(g, movie, Child(rows, 22), KindName(g, value, 0));
  } else if (row == 2) {
    if (before == 3) {
      online_mode::SetNodeText(g, movie, Child(rows, 25), 417);
    } else {
      online_mode::SetNodeText(g, movie, Child(rows, 25), 8, uint32_t(before + 1));
    }
    if (value == 3) {
      online_mode::SetNodeText(g, movie, Child(rows, 28), 417);
    } else {
      online_mode::SetNodeText(g, movie, Child(rows, 28), 8, uint32_t(value + 1));
    }
  }
}

void SessionRoomShowHostSetting(Guest& g, SessionRoomScreen* room, uint32_t row, int32_t value,
                                int32_t before) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  MovieGroup* rows = Group(movie, 2, room->cursor_scene);
  if (row == 0) {
    online_mode::SetNodeText(g, movie, Child(rows, 13), KindName(g, before, 1));
    online_mode::SetNodeText(g, movie, Child(rows, 16), KindName(g, value, 1));
  } else if (row == 1) {
    online_mode::SetNodeText(g, movie, Child(rows, 19), 8, uint32_t(before + 1));
    online_mode::SetNodeText(g, movie, Child(rows, 22), 8, uint32_t(value + 1));
  } else if (row == 2) {
    online_mode::SetNodeText(g, movie, Child(rows, 25), OnOffPicture(g, uint32_t(before)));
    online_mode::SetNodeText(g, movie, Child(rows, 28), OnOffPicture(g, uint32_t(value)));
  }
}

// The help lines: SessionRoom::HostHelp (sub_82269C08) for the host's rows,
// GuestHelp (sub_82269D20), MenuHelp (sub_82269DE8) and SettingsHelp
// (sub_82269EA0, `editing` the last row's on / off).
void SessionRoomHostHelp(Guest& g, SessionRoomScreen* room, uint32_t row) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  uint32_t string = 0;
  switch (row) {
    case 0: string = room->unknown_9716 != 0 ? 954 : 975; break;
    case 1: string = 955; break;
    case 2: string = 956; break;
    case 3:
      if (Word(OnlineWords::kRanked) == 0) {
        string = 982;
      } else {
        string = room->unknown_9708 == 0 ? 957 : 976;
      }
      break;
    case 4: string = 958; break;
    default: break;
  }
  Help(g, movie, string);
}

void SessionRoomGuestHelp(Guest& g, uint32_t row) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RoomMovie();
  constexpr uint32_t kStrings[] = {959, 956, 958};
  Help(g, movie, row < 3 ? kStrings[row] : 0);
}

void SessionRoomMenuHelp(Guest& g, SessionRoomScreen* room, uint32_t row) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RoomMovie();
  Help(g, movie, room->row_count - 1 == row ? 979 : row + 945);
}

void SessionRoomSettingsHelp(Guest& g, SessionRoomScreen* room, uint32_t row, int32_t editing) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  uint32_t string = 0;
  if (room->row_count - 1 == row) {
    if (editing == 0) {
      string = 978;
    } else {
      string = room->toggle == 0 ? 980 : 981;
    }
  } else {
    constexpr uint32_t kStrings[] = {950, 951, 953};
    string = row < 3 ? kStrings[row] : 0;
  }
  Help(g, movie, string);
}

// ---- The transitions (Draw's table, 0 to 28): `started` the pages' word;
// true once the transition has ended.

// 0 (SessionRoom::IntroSettings, sub_8226AE90): the host's settings page
// shown (its panel by the match kind), faded in.
bool SessionRoomIntroSettings(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    ResetNodeFields(g, movie, -1, 9);
    const bool ranked = !PrivateMatch();
    const float top = ranked ? kRankedPanelTop : kPrivatePanelTop;
    const float bottom = ranked ? kRankedPanelBottom : kPrivatePanelBottom;
    UiMovieFindNode(movie, 4, 1)->y = top;
    UiMovieFindNode(movie, 4, 2)->y = top;
    UiMovieFindNode(movie, 4, 0)->y = bottom;
    Child(Group(movie, 4, 2), 4)->visible = ranked ? 1 : 0;
    MovieGroup* panel = Group(movie, 4, 0);
    online_mode::SetNodeText(g, movie, Child(panel, 5), 318);
    online_mode::SetNodeText(g, movie, Child(panel, 6), 320);
    online_mode::SetNodeText(g, movie, Child(panel, 7), 321);
    online::SetText(g, movie, 4, 8, 314);
    SessionRoomMenuHelp(g, room, uint32_t(int32_t(RoomCursor()->row)));
    for (uint32_t row = 0; row < 3; row++) {
      SessionRoomShowPrivateSetting(g, room, row, int32_t(room->settings[row]), int32_t(room->settings[row]));
    }
    ShowHostPicture(g);
    PlaceCursor(room, movie);
    PlayAndLoop(g, movie, 0);
    PlayAndLoop(g, movie, 255);
    PlayNamed(g, movie, 256);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// 1 (SessionRoom::ShowRows, sub_822684E8): the list's rows' animations
// stopped and the cursor's looped.
bool SessionRoomShowRows(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishRows(g, room, movie, room->row_count);
    PlayNamed(g, movie, room->row_animations + RoomCursor()->row);
    LoopNamed(movie, room->row_animations + RoomCursor()->row);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 2 (SessionRoom::MenuRowChange, sub_8226B1B8)
bool SessionRoomMenuRowChange(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishCursorAnimations(g, room, true);
    PlayNamed(g, movie, room->row_animations + RoomCursor()->row);
    LoopNamed(movie, room->row_animations + RoomCursor()->row);
    ShowRowMove(g, room, movie, true);
    const uint32_t row = uint32_t(int32_t(RoomCursor()->row));
    if (MatchMenuRow() == 2) {
      SessionRoomSettingsHelp(g, room, row, 0);
    } else {
      SessionRoomMenuHelp(g, room, row);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 3 and 4 (SessionRoom::EditSetting, sub_8226A0E8): the setting's row with
// its value, its animation (`forward`: 50 or 109, else 54 or 113 + the row).
bool SessionRoomEditSetting(Guest& g, SessionRoomScreen* room, u32_be* started, int32_t forward) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    int32_t animation = 0;
    const uint32_t row = uint32_t(int32_t(RoomCursor()->row));
    if (MatchMenuRow() == 1) {
      if (row < 3) {
        SessionRoomShowPrivateSetting(g, room, row, int32_t(room->settings[row]), int32_t(room->settings[row]));
      }
      animation = forward == 1 ? 50 : 54;
    } else if (MatchMenuRow() == 2) {
      if (row < 3) {
        SessionRoomShowHostSetting(g, room, row, int32_t(room->settings[row + 1]),
                                   int32_t(room->settings[row + 1]));
      }
      animation = forward == 1 ? 109 : 113;
    }
    PlayNamed(g, movie, animation + RoomCursor()->row);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 5 (SessionRoom::ShowHostRows, sub_822685B8): the host's rows' animations
// stopped and the cursor's looped (no movie run).
bool SessionRoomShowHostRows(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishRows(g, room, movie, room->row_count + 1);
    PlayHostRow(g, room, movie);
    *started = 1;
  }
  return true;
}

// 6 (SessionRoom::HostRowChange, sub_8226B2F8)
bool SessionRoomHostRowChange(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishCursorAnimations(g, room, false);
    FinishRows(g, room, movie, room->row_count + 1);
    PlayHostRow(g, room, movie);
    ShowRowMove(g, room, movie, false);
    SessionRoomSettingsHelp(g, room, uint32_t(int32_t(RoomCursor()->row)), 1);
  }
  RunUiMovie(g, movie);
  return true;
}

// 7 and 8 (SessionRoom::EditHostSetting, sub_82269FA0): the host's row
// edited (`forward`: animation 168 + the row, else 172); its last row is
// the on / off.
bool SessionRoomEditHostSetting(Guest& g, SessionRoomScreen* room, u32_be* started, int32_t forward) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    const int32_t animation = forward == 1 ? 168 : 172;
    const uint32_t row = uint32_t(int32_t(RoomCursor()->row));
    if (row < 2) {
      SessionRoomShowHostSetting(g, room, row, int32_t(room->settings[row + 1]),
                                 int32_t(room->settings[row + 1]));
    }
    if (RoomCursor()->row == 2) {
      FinishNamed(g, movie, 179);
      FinishNamed(g, movie, 180);
      PlayAndLoop(g, movie, int32_t(room->toggle) + 179);
      SessionRoomSettingsHelp(g, room, uint32_t(int32_t(RoomCursor()->row)), 1);
    } else {
      PlayNamed(g, movie, RoomCursor()->row + animation);
    }
    *started = 1;
  }
  const bool ended = RunUiMovie(g, movie) == 0;
  return RoomCursor()->row == 2 ? true : ended;
}

// 9 (SessionRoom::IntroSessions, sub_8226B480): the private sessions' list.
bool SessionRoomIntroSessions(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    MovieGroup* card = Group(movie, 7, 4);
    online_mode::SetNodeText(g, movie, Child(card, 10), 317);
    online_mode::SetNodeText(g, movie, Child(card, 11), 318);
    online_mode::SetNodeText(g, movie, Child(card, 12), 319);
    ShowThreeButtons(g);
    Help(g, movie, 949);
    SessionRoomShowSessions(g, room, RoomCursor()->row);
    SessionRoomShowSession(g, room, uint32_t(int32_t(RoomCursor()->row)));
    if (room->session_count > 7) {
      online::ShowNode(g, movie, 7, 2);
    } else {
      online::HideNode(g, movie, 7, 2);
    }
    if (UiMovieIsNamedActive(movie, 251) == 1) {  // UiMovie::IsNamedActive
      FinishNamed(g, movie, 251);
    }
    FinishNamed(g, movie, room->row_animations + 3);
    PlayNamed(g, movie, 257);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 10 (SessionRoom::ShowSessionRows, sub_822686B8)
bool SessionRoomShowSessionRows(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    for (int32_t i = 0; i < 7; i++) {
      FinishNamed(g, movie, 199 + i);
    }
    PlayAndLoop(g, movie, 251);
    PlayAndLoop(g, movie, RoomCursor()->row + 199);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 11 (SessionRoom::BackToMenu, sub_82268790)
bool SessionRoomBackToMenu(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    ShowOneButton(g);
    PlaceCursor(room, movie);
    PlayNamed(g, movie, 260);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 12 (SessionRoom::SessionRowChange, sub_8226B638): the list scrolled when
// it holds more than seven (the arrows when the window stayed), the picked
// session shown.
bool SessionRoomSessionRowChange(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 207);
    FinishNamed(g, movie, 206);
    if (room->session_count > 7) {
      FinishNamed(g, movie, int32_t(RoomCursor()->unknown_52) + 199);
      SessionRoomShowSessions(g, room, RoomCursor()->row - int32_t(RoomCursor()->unknown_48));
      SessionRoomShowSession(g, room, uint32_t(int32_t(RoomCursor()->row)));
      PlayAndLoop(g, movie, int32_t(RoomCursor()->unknown_48) + 199);
      const MenuCursor* cursor = RoomCursor();
      if (cursor->unknown_52 == cursor->unknown_48) {
        if (cursor->moved == -1) {
          PlayNamed(g, movie, 207);
        } else if (cursor->moved == 1) {
          PlayNamed(g, movie, 206);
        }
      }
    } else {
      FinishNamed(g, movie, RoomCursor()->previous_row + 199);
      SessionRoomShowSessions(g, room, 0);
      SessionRoomShowSession(g, room, uint32_t(int32_t(RoomCursor()->row)));
      PlayAndLoop(g, movie, RoomCursor()->row + 199);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// The waiting room's page set up: SessionRoom::SetUpHostRoom (sub_8226E278)
// with the host's tabs and help, SetUpGuestRoom (sub_8226E3F8) with the
// guest's: the rules, both cards, the host picture and the cursor.
void SessionRoomSetUpHostRoom(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  MovieGroup* tabs = Group(movie, 8, 1);
  online_mode::SetNodeText(g, movie, Child(tabs, 5), 310);
  online_mode::SetNodeText(g, movie, Child(tabs, 6), 311);
  online_mode::SetNodeText(g, movie, Child(tabs, 7), 110);
  online_mode::SetNodeText(g, movie, Child(tabs, 8), 313);
  online_mode::SetNodeText(g, movie, Child(tabs, 9), 115);
  SessionRoomHostHelp(g, room, uint32_t(int32_t(RoomCursor()->row)));
  SessionRoomShowRules(g);
  SessionRoomShowHostCard(g, 1, 1);
  SessionRoomShowGuestCard(g, 0, 0);
  ShowHostPicture(g);
  PlaceCursor(room, movie);
  FinishNamed(g, movie, 248);
  PlayNamed(g, movie, 249);
}

void SessionRoomSetUpGuestRoom(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  ShowTwoButtons(g, 2, 8);
  MovieGroup* tabs = Group(movie, 8, 1);
  online_mode::SetNodeText(g, movie, Child(tabs, 5), 308);
  online_mode::SetNodeText(g, movie, Child(tabs, 6), 110);
  online_mode::SetNodeText(g, movie, Child(tabs, 7), 115);
  ClearNodeText(g, movie, Child(tabs, 8));
  ClearNodeText(g, movie, Child(tabs, 9));
  SessionRoomGuestHelp(g, uint32_t(int32_t(RoomCursor()->row)));
  SessionRoomShowRules(g);
  SessionRoomShowHostCard(g, 0, 1);
  SessionRoomShowGuestCard(g, 1, 1);
  ShowHostPicture(g);
  PlaceCursor(room, movie);
  FinishNamed(g, movie, 248);
  PlayNamed(g, movie, 249);
}

// 13 and 15 (SessionRoom::ToHostRoom sub_82268858, ToGuestRoom
// sub_82268A28): the waiting room's page, animation 262 or 258.
bool SessionRoomToRoom(Guest& g, SessionRoomScreen* room, u32_be* started, bool host) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    if (host) {
      SessionRoomSetUpHostRoom(g, room);
    } else {
      SessionRoomSetUpGuestRoom(g, room);
    }
    PlayNamed(g, movie, host ? 262 : 258);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 14 and 16 (SessionRoom::IntroHostRoom sub_822688E0, IntroGuestRoom
// sub_82268AB0): the waiting room as the screen opens, faded in; ended once
// the fade and the movie's run have.
bool SessionRoomIntroRoom(Guest& g, SessionRoomScreen* room, u32_be* started, bool host) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    ResetNodeFields(g, movie, -1, 9);
    if (host) {
      SessionRoomSetUpHostRoom(g, room);
    } else {
      SessionRoomSetUpGuestRoom(g, room);
    }
    PlayAndLoop(g, movie, 0);
    PlayAndLoop(g, movie, 255);
    PlayNamed(g, movie, host ? 264 : 259);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    room->intro_ended = 0;
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    room->intro_ended = 1;
  }
  return FadesDone() && room->intro_ended != 0;
}

// 17 (SessionRoom::ShowHostTabs, sub_82268BF8): the host's tabs: those it
// can't change grayed, the cursor's row looped unless it's on the first
// (fixed) row of the host's settings.
bool SessionRoomShowHostTabs(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishRows(g, room, movie, 4);
    FinishNamed(g, movie, room->down_animation);
    FinishNamed(g, movie, room->up_animation);
    PlaceCursor(room, movie);
    if (room->unknown_9716 == 0 && MatchMenuRow() == 2) {
      TabColor(movie, 5, kGray);
    }
    if ((room->unknown_9708 == 1 || Word(OnlineWords::kRanked) == 0) && MatchMenuRow() == 2) {
      TabColor(movie, 8, kGray);
    }
    if (!(room->unknown_9716 == 0 && RoomCursor()->row == 0 && MatchMenuRow() == 2)) {
      PlayNamed(g, movie, room->row_animations + RoomCursor()->row);
      LoopNamed(movie, room->row_animations + RoomCursor()->row);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 18 (SessionRoom::HostRowChange, sub_8226B800): the host's cursor moved;
// on a fixed row (the first when unknown_9716 is clear, the fourth when
// the session can't change it) the ready banner plays instead.
bool SessionRoomHostTabChange(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    const bool fixed_fourth = room->unknown_9708 == 1 || Word(OnlineWords::kRanked) == 0;
    bool previous = true;
    if (MatchMenuRow() == 2) {
      const int32_t was = RoomCursor()->previous_row;
      if ((was == 3 && fixed_fourth) || (was == 0 && room->unknown_9716 == 0)) {
        previous = false;
      }
    }
    FinishCursorAnimations(g, room, previous);
    const int32_t row = RoomCursor()->row;
    const bool on_fixed = (fixed_fourth && row == 3 && MatchMenuRow() == 2) ||
                          (room->unknown_9716 == 0 && row == 0 && MatchMenuRow() == 2);
    if (on_fixed) {
      PlayReadyBanner(g, movie);
    } else if (!NamedActive(g, movie, RoomCursor()->row + room->row_animations)) {
      PlayNamed(g, movie, RoomCursor()->row + room->row_animations);
      LoopNamed(movie, RoomCursor()->row + room->row_animations);
    }
    ShowCursorMove(g, room, false);
    if (MatchMenuRow() == 2) {
      SessionRoomHostHelp(g, room, uint32_t(int32_t(RoomCursor()->row)));
    } else {
      SessionRoomGuestHelp(g, uint32_t(int32_t(RoomCursor()->row)));
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 19 and 20 (SessionRoom::GrayTabs sub_82268DD8, LightTabs sub_82268F28):
// the five tabs grayed (animation 248) or lit (249, then 210).
bool SessionRoomGrayTabs(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 210);
    for (uint32_t child = 5; child <= 9; child++) {
      TabColor(movie, child, kGray);
    }
    PlayAndLoop(g, movie, 248);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

bool SessionRoomLightTabs(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 248);
    for (uint32_t child = 5; child <= 9; child++) {
      TabColor(movie, child, kLit);
    }
    PlayNamed(g, movie, 249);
    PlayNamed(g, movie, 210);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 21 (SessionRoom::LightFirstTab, sub_8226B9F8)
bool SessionRoomLightFirstTab(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    if (RoomCursor()->row == 0) {
      SessionRoomHostHelp(g, room, 0);
    }
    TabColor(movie, 5, kLit);
    if (RoomCursor()->row == 0) {
      PlayNamed(g, movie, room->row_animations);
      LoopNamed(movie, room->row_animations + RoomCursor()->row);
    }
    PlayAndLoop(g, movie, 248);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 22 (SessionRoom::GrayFirstTab, sub_8226BB10)
bool SessionRoomGrayFirstTab(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    if (RoomCursor()->row == 0) {
      SessionRoomHostHelp(g, room, 0);
    }
    if (RoomCursor()->row == 0) {
      FinishNamed(g, movie, room->row_animations);
      PlayReadyBanner(g, movie);
    }
    FinishNamed(g, movie, 248);
    TabColor(movie, 5, kGray);
    PlayNamed(g, movie, 249);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 23 and 24 (SessionRoom::GuestJoined sub_8226D5D0, GuestLeft
// sub_8226D6B8): the guest's card shown (its fourth tab gray) or cleared
// (lit).
bool SessionRoomGuestJoined(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    if (RoomCursor()->row == 3) {
      SessionRoomHostHelp(g, room, 3);
    }
    SessionRoomShowGuestCard(g, 0, 1);
    if (UiMovieIsNamedActive(movie, room->row_animations + 3) == 1) {  // UiMovie::IsNamedActive
      FinishNamed(g, movie, room->row_animations + 3);
    }
    TabColor(movie, 8, kGray);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

bool SessionRoomGuestLeft(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    if (RoomCursor()->row == 3) {
      SessionRoomHostHelp(g, room, 3);
    }
    TabColor(movie, 8, kLit);
    SessionRoomShowGuestCard(g, 0, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 25 (SessionRoom::IntroHostSettings, sub_8226BC58): the host's settings
// page as the screen opens (the voice row by the match kind), faded in.
bool SessionRoomIntroHostSettings(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    ResetNodeFields(g, movie, -1, 9);
    const uint32_t ranked_shown = PrivateMatch() ? 1 : 0;
    MovieGroup* side = Group(movie, 5, 2);
    MovieGroup* panel = Group(movie, 5, 0);
    Child(side, 3)->visible = ranked_shown;
    Child(panel, 7)->visible = ranked_shown;
    MovieGroup* texts = Group(movie, 5, 0);
    online_mode::SetNodeText(g, movie, Child(texts, 5), 320);
    online_mode::SetNodeText(g, movie, Child(texts, 6), 321);
    online_mode::SetNodeText(g, movie, Child(texts, 7), 323);
    online::SetText(g, movie, 5, 8, 4);
    SessionRoomSettingsHelp(g, room, uint32_t(int32_t(RoomCursor()->row)), 0);
    for (uint32_t row = 0; row < 3; row++) {
      SessionRoomShowHostSetting(g, room, row, int32_t(room->settings[row + 1]),
                                 int32_t(room->settings[row + 1]));
    }
    ShowHostPicture(g);
    PlaceCursor(room, movie);
    PlayAndLoop(g, movie, 0);
    PlayAndLoop(g, movie, 255);
    PlayNamed(g, movie, 261);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// 26 (SessionRoom::ToHostSettings, sub_8226BEF0): the host's settings page
// from the room.
bool SessionRoomToHostSettings(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    MovieGroup* texts = Group(movie, 6, 0);
    online_mode::SetNodeText(g, movie, Child(texts, 5), 320);
    online_mode::SetNodeText(g, movie, Child(texts, 6), 321);
    online_mode::SetNodeText(g, movie, Child(texts, 7), 322);
    online::SetText(g, movie, 6, 15, 4);
    online::SetText(g, movie, 6, 18, 5);
    online::HideNode(g, movie, 1, 1);
    SessionRoomShowHostSetting(g, room, 0, int32_t(room->settings[1]), int32_t(room->settings[1]));
    SessionRoomShowHostSetting(g, room, 1, int32_t(room->settings[2]), int32_t(room->settings[2]));
    SessionRoomSettingsHelp(g, room, uint32_t(int32_t(RoomCursor()->row)), 1);
    FinishRows(g, room, movie, room->row_count + 1);
    PlaceCursor(room, movie);
    PlayNamed(g, movie, 263);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 27 (SessionRoom::ToRoomFromSettings, sub_8226C0C0)
bool SessionRoomToRoomFromSettings(Guest& g, SessionRoomScreen* room, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    SessionRoomHostHelp(g, room, uint32_t(int32_t(RoomCursor()->row)));
    if (room->unknown_9708 == 1) {
      ShowTwoButtons(g, 2, 8);
    } else {
      ShowOneButton(g);
    }
    SessionRoomShowRules(g);
    PlayNamed(g, movie, 265);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 28 (SessionRoom::FadeOut, sub_82269088)
bool SessionRoomFadeOut(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RoomMovie();
  if (*started == 0) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}


// ---- The page ticks, the room's set-up and its messages

namespace {

// Messages.
constexpr uint32_t kMessageWaitNotice = 16;  // Type12Dialog10, its kind first
constexpr uint32_t kMessageBoard = 17;       // The picked session's board (the session list).
constexpr uint32_t kMessageNotice = 18;      // Type12Dialog12, its kind first
constexpr uint32_t kMessageQuestion = 19;    // Type12Dialog13, its kind first
constexpr uint32_t kMessageRace = 27;        // The race starts.
constexpr uint32_t kMessageWaitDone = 37;
constexpr uint32_t kMessageRequestOk = 39;
constexpr uint32_t kMessageRequestFailed = 40;

// The online layer's net states (Network::SetState, wrapped) and its words.
constexpr uint32_t kNetOffline = 3;
constexpr uint32_t kNetHosting = 5;
constexpr uint32_t kNetSearching = 8;
constexpr uint32_t kNetLobby = 4096;
constexpr uint32_t kNetStart = 4102;
constexpr uint32_t kRequestPending = 997;  // Xbox Live: ERROR_IO_PENDING
constexpr uint32_t kSessionPrivateFlag = 0x10;
constexpr uint32_t kServiceTimeout = 10000;  // ms
constexpr uint32_t kLastContact = 0x826B6DA8;
constexpr uint32_t kPlayerAverage = 0x8280F12C;  // The player's average points (the search's range).
constexpr uint32_t kPickedSession = 0x8280F148;  // The session list's row picked.
constexpr uint32_t kCardUser = 0x82608AE4;       // The user the profile cards are shown to.
// The game's lobby waits: -1 none, on the host and the joiner.
constexpr uint32_t kHostWait = 0x82608AC0;
constexpr uint32_t kJoinerWait = 0x82608ABC;
// The other console's state as its messages set it: ready (16 and 17), its
// car's three parts asked for (18 to 20) and received (the car's id 72 and
// the -999 marks until then).
constexpr uint32_t kGuestReady = 0x826B65B4;
constexpr uint32_t kPartAsked[3] = {0x826B65BC, 0x826B65C8, 0x826B65CC};
constexpr uint32_t kPeerCarId = 0x826B65E8 + 12;
constexpr uint32_t kPeerCarPartB = 0x826B68E0 + 344;
constexpr uint32_t kPeerCarPartC = 0x826B6AC0 + 24;
constexpr uint32_t kNoCarYet = 72;
constexpr int32_t kNoPartYet = -999;
constexpr uint32_t kJoinerPeerRecord = 0x826B6DD8;
constexpr uint32_t kMatchPoints = 0x826B60FC;  // +4: -1 until sent.
// The session's properties (Xbox Live): the game mode (context 2), race
// count, the ranked word, the search's points range, the host's figures,
// name and online id, and the session's course.
constexpr uint32_t kPropertyUnknown6D4C = 0x826B6D4C;
constexpr uint32_t kPropertyRanked = 0x826B6D54;
constexpr uint32_t kPropertyRaces = 0x826B6D58;
constexpr uint32_t kPropertyWins = 0x826B6D60;
constexpr uint32_t kPropertyPoints = 0x826B6D68;
constexpr uint32_t kPropertyName = 0x826B6D70;  // Two 64-bit words.
constexpr uint32_t kPropertyUserId = 0x826B6D80;
constexpr uint32_t kSearchLow = 0x826B6D88;
constexpr uint32_t kSearchHigh = 0x826B6D8C;
constexpr uint32_t kSearchSetting = 0x826B6D90;
constexpr uint32_t kSessionCourse = 0x826B65E0;
constexpr float kSearchLowScale = 0.8f;   // 0x82001068
constexpr float kSearchHighScale = 1.2f;  // 0x820029AC

// The audio manager's cues: the menu's (1) stopped and the room's (3).
constexpr uint32_t kAudioManager = 0x826B5960;
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kMenuCue = 1;
constexpr uint32_t kRoomCue = 3;

// The room's messages to the other console (Network::SendReliable).
struct RoomMessage {
  static constexpr uint8_t kCarPartA = 13;  // CarDataPayload: 760 bytes
  static constexpr uint8_t kCarPartB = 14;  // 480
  static constexpr uint8_t kCarPartC = 15;  // 640
  static constexpr uint8_t kReady = 16;
  static constexpr uint8_t kNotReady = 17;
  static constexpr uint8_t kAskCarPartA = 18;
  static constexpr uint8_t kAskCarPartB = 19;
  static constexpr uint8_t kAskCarPartC = 20;
  static constexpr uint8_t kLobbyStatus = 23;
  static constexpr uint8_t kCourse = 24;
  static constexpr uint8_t kRules = 25;
};

ScreenPages* RoomPages() { return At<ScreenPages>(Word(kSessionRoomPages)); }
NetSession* Session() { return At<NetSession>(NetSession::kAddress); }
PeerList* Peers() { return At<PeerList>(PeerList::kAddress); }
bool HasPeer() { return Peers()->first.address != Peers()->last.address; }
uint32_t FirstPeerAddress() { return Peers()->first->address; }
uint32_t JoinerAddress() { return At<NetPlayers>(kJoinerPeerRecord)->address; }

void PostAnswer(SessionRoomScreen* room, MessageDispatcher* dispatcher, uint32_t answer) {
  QueueMessage(dispatcher, kMessageWaitDone);
  QueueMessage(dispatcher, answer);
  room->unknown_9648 = 1;
}
bool RequestPending() { return Word(OnlineRequestWords::kRequest) == kRequestPending; }
// Xbox Live: XGetOverlappedExtendedError: below 0 a failure.
int32_t RequestError(Guest& g) { return int32_t(threads::SystemOverlappedExtendedError(g, At<OverlappedRecord>(OnlineRequestWords::kRequest))); }

// The cursor's list: its rows, its picture's node and its animations.
void SetUpList(SessionRoomScreen* room, uint32_t rows, int32_t scene, int32_t node, uint32_t child,
               int32_t row_animations, int32_t down, int32_t up) {
  room->row_count = rows;
  room->cursor_scene = scene;
  room->cursor_node = node;
  room->cursor_child = child;
  room->row_animations = row_animations;
  room->down_animation = down;
  room->up_animation = up;
}
void MoveCursorTo(MenuCursor* cursor, int32_t row) {
  const int32_t was = cursor->row;
  cursor->row = row;
  cursor->previous_row = was;
}
// The session list's cursor (`count` sessions; more than seven scroll).
void SetUpSessionCursor(MenuCursor* cursor, int32_t count) {
  cursor->first_row = 0;
  cursor->wraps = 0;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->last_row = count - 1;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  if (count > 7) {
    cursor->unknown_44 = 0;
    cursor->unknown_56 = 0;
    cursor->unknown_60 = 7;
  } else {
    cursor->wrapped = 0;
    cursor->unknown_48 = 0;
    cursor->unknown_52 = 0;
    cursor->shoulders_step_rows = 0;
  }
}

// The audio manager's menu cue stopped (its words at `bank_at` and
// `cue_at`) and `cue` played (its words at `play_bank_at`, `play_cue_at`),
// all on the caller's frame.
void SwitchCue(Guest& g, StackFrame& frame, uint32_t bank_at, uint32_t cue_at, uint32_t stop_cue,
               uint32_t play_bank_at, uint32_t play_cue_at, uint32_t play_cue) {
  *At<u32_be>(frame.Local(cue_at)) = stop_cue;
  *At<u32_be>(frame.Local(bank_at)) = kMenuBank;
  g.CallVirtual(At<void>(Word(kAudioManager)), AudioManagerSlots::kStopCue, frame.Local(bank_at),
                frame.Local(cue_at));
  *At<u32_be>(frame.Local(play_bank_at)) = kMenuBank;
  *At<u32_be>(frame.Local(play_cue_at)) = play_cue;
  PlaySoundCue(g, At<guest::u32_be>(frame.Local(play_bank_at)),
               At<guest::u32_be>(frame.Local(play_cue_at)));  // Sound::Play
}

// The session left from the waiting room: the session ended, offline.
void LeaveEndedSession(Guest& g) {
  SystemLinkEndSession(g);
  online::ShowPage(RoomPages(), 14);
  ShowOneButton(g);
  Session()->status_text = 0;
  sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
}

// A message to the other console built on the caller's frame at `at` (only
// its type and payload written, as the original), sent reliably.
NetMessage* MessageAt(StackFrame& frame, uint32_t at, uint8_t type) {
  NetMessage* message = At<NetMessage>(frame.Local(at));
  message->type = type;
  return message;
}

}  // namespace

// SessionRoom::SetUpFrame (sub_822671A0): the frame's one button (the
// second's pictures set) and the pair's words.
void SessionRoomSetUpFrame(Guest& g) {
  ShowOneButton(g);
  UiMovie* movie = RoomMovie();
  SetRoomNodeTexture(g, movie, 1, 6, 1);
  SetRoomNodeTexture(g, movie, 1, 7, 1);
  u32_be* pair = At<u32_be>(Word(kSessionRoomPair));
  pair[0] = 1;
  At<u32_be>(Word(kSessionRoomPair))[1] = 0;
}

// SessionRoom::Start (sub_8226A248, state 4): the room's words reset and its
// first page: back from a race the room (host or guest), in a session the
// room again, else the private match's settings (the match menu's row 1)
// or the host's (row 2).
void SessionRoomStart(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 144);
  room->unknown_9640 = 0;
  room->pages_active = 1;
  room->unknown_9648 = 0;
  room->accept_open = 1;
  room->toggle = 0;
  room->session_count = 0;
  room->unknown_9712 = 0;
  room->unknown_9716 = 0;
  room->intro_ended = 1;
  room->base.unknown_9624 = 0;
  room->base.unknown_9628 = 0;
  room->base.unknown_9636 = 0;
  room->unknown_9728 = 0;
  SetUpList(room, 0, 0, 0, 0, 0, 0, 0);
  for (u32_be& setting : room->settings) {
    setting = 0;
  }
  room->unknown_9708 = 0;
  SessionRoomSetUpFrame(g);
  if (Word(kOnlineBackToRoom) == 1) {
    SavedCar* car = At<SavedCar>(Word(Type12Words::kGarageStage) + 832);
    GarageCarReset(g, reinterpret_cast<GarageCar*>(car));  // GarageCar::Reset
    CarSetModelAndClass(g, car, 0);
    SetUpList(room, 3, 8, 1, 0, 210, 221, 220);
    StartTransition(RoomPages(), 16, 17, 5);
    ResetCursor(RoomCursor(), 2);
    OnlineEventsNote(1);
    OnlineEventsNote(6);
    Word(kOnlineBackToRoom) = 0;
    Word(Type12Words::kMenuRow) = 0;
  } else if (Word(OnlineWords::kNetState) - 4096 <= 12) {
    NetSession* session = Session();
    if (room->unknown_9708 == 1 || session->hosting == 0) {
      OnlineEventsNote(1);
      OnlineEventsNote(6);
    }
    if (session->hosting == 1) {
      SetUpList(room, 5, 8, 1, 0, 210, 221, 220);
      StartTransition(RoomPages(), 14, 17, 4);
      ResetCursor(RoomCursor(), 4);
      MoveCursorTo(RoomCursor(), room->back_to_lobby == 1 ? 2 : 0);
    } else {
      SwitchCue(g, frame, 84, 80, kMenuCue, 92, 88, kRoomCue);
      SetUpList(room, 3, 8, 1, 0, 210, 221, 220);
      StartTransition(RoomPages(), 16, 17, 5);
      ResetCursor(RoomCursor(), 2);
      MoveCursorTo(RoomCursor(), room->back_to_lobby == 1 ? 1 : 0);
    }
  } else if (Word(Type12Words::kMenuRow) == 1) {
    SetUpList(room, 4, 4, 0, 0, 59, 18, 17);
    StartTransition(RoomPages(), 0, 1, 0);
    ResetCursor(RoomCursor(), 3);
    MoveCursorTo(RoomCursor(), PrivateMatch() ? 1 : 0);
    room->settings[0] = 0;
    room->settings[2] = 3;
    room->settings[1] = 6;
  } else if (Word(Type12Words::kMenuRow) == 2) {
    SetUpList(room, 4, 5, 0, 0, 118, 77, 76);
    StartTransition(RoomPages(), 25, 1, 1);
    ResetCursor(RoomCursor(), 3);
    room->settings[1] = 6;
    room->settings[2] = 1;
    room->settings[3] = 0;
  }
  room->back_to_lobby = 0;
}

// SessionRoom::Answer (sub_8226A7A8, message 38): a dialog's answer, by page
// (yes with accept open, else no); nothing while leaving.
void SessionRoomAnswer(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 176);
  if (room->base.unknown_9624 == 1 || room->base.unknown_9632 == 1 || room->base.unknown_9628 == 1 ||
      room->base.unknown_9636 == 1) {
    return;
  }
  ScreenPages* pages = RoomPages();
  const int32_t page = pages->page;
  if (room->accept_open == 1) {
    switch (page) {
      case 3:
        online::ShowPage(pages, 13);
        break;
      case 4:
      case 5:
        SwitchCue(g, frame, 116, 112, kRoomCue, 124, 120, kMenuCue);
        SystemLinkEndSession(g);
        StartTransition(RoomPages(), 28, kNoPage, 19);
        break;
      case 8:
        if (room->unknown_9712 == 0) {
          StartTransition(pages, 9, 10, 3);
        } else {
          online::ShowPage(pages, 3);
          SessionRoomShowSessions(g, room, 0);
          SessionRoomShowSession(g, room, 0);
        }
        SetUpSessionCursor(RoomCursor(), room->session_count);
        room->unknown_9712 = 0;
        break;
      case 9:
        SwitchCue(g, frame, 84, 80, kMenuCue, 92, 88, kRoomCue);
        room->unknown_9708 = 0;
        SetUpList(room, 5, 8, 1, 0, 210, 221, 220);
        StartTransition(RoomPages(), 13, 17, 4);
        ResetCursor(RoomCursor(), 4);
        break;
      case 10:
        SwitchCue(g, frame, 100, 96, kMenuCue, 108, 104, kRoomCue);
        SetUpList(room, 3, 8, 1, 0, 210, 221, 220);
        StartTransition(RoomPages(), 15, 17, 5);
        ResetCursor(RoomCursor(), 2);
        break;
      case 14:
        StartTransition(pages, 28, kNoPage, 19);
        break;
      case 15:
      case 17:
        if (page == 15 && room->unknown_9712 == 0) {
          online::ShowPage(pages, 0);
        } else {
          SetUpList(room, 4, 4, 0, 0, 59, 18, 17);
          StartTransition(pages, 11, 1, 0);
          ResetCursor(RoomCursor(), 3);
          MoveCursorTo(RoomCursor(), PrivateMatch() ? 1 : 0);
        }
        if (page == 15) {
          room->unknown_9712 = 0;
        }
        break;
      case 16:
        online::ShowPage(pages, 1);
        break;
      default:
        break;
    }
  } else {
    switch (page) {
      case 3: {
        MenuCursor* cursor = RoomCursor();
        SetUpSessionCursor(cursor, room->session_count);
        MoveCursorTo(cursor, int32_t(Word(kPickedSession)));
        cursor->unknown_48 = room->unknown_9640;
        cursor->unknown_52 = room->unknown_9640;
        break;
      }
      case 4:
        if (room->unknown_9708 == 1) {
          ShowTwoButtons(g, 2, 8);
        } else {
          ShowOneButton(g);
        }
        break;
      case 5:
        ShowTwoButtons(g, 2, 8);
        break;
      case 7:
      case 9:
        online::ShowPage(pages, 16);
        break;
      case 8:
        online::ShowPage(pages, 15);
        break;
      case 10:
        online::ShowPage(pages, 17);
        break;
      case 14:
        online::ShowPage(pages, 19);
        break;
      default:
        break;
    }
  }
  room->pages_active = 1;
  room->unknown_9648 = 0;
}


// ---- The settings pages (0 the private match's, 1 the host's): left and
// right change the row's setting, accept on the last row (3) searches or
// hosts (the wait notice), on another row moves to it; cancel leaves.

namespace {

struct SettingsMenu {
  // The row skipped (a private match has no first row; a ranked host no third).
  bool (*skip)(const MenuCursor* cursor);
  void (*skip_move)(MenuCursor* cursor);
  uint32_t first_setting;  // settings[] of row 0.
  uint32_t counts[3];      // Each row's values.
  int32_t page;
  uint32_t wait_kind;      // The wait notice's kind on the last row.
};

bool SkipPrivateFirstRow(const MenuCursor* cursor) {
  return Word(Type12Words::kPrivateMatch) == 1 && cursor->row == 0;
}
void MovePastPrivateFirstRow(MenuCursor* cursor) {
  const int32_t was = cursor->previous_row;
  if (was == 1) {
    cursor->row = 3;
    cursor->previous_row = 1;
  } else {
    cursor->row = 1;
    cursor->previous_row = 3;
  }
}
bool SkipRankedThirdRow(const MenuCursor* cursor) { return !PrivateMatch() && cursor->row == 2; }
void MovePastRankedThirdRow(MenuCursor* cursor) {
  if (cursor->moved == -1) {
    cursor->row = 1;
    cursor->previous_row = 3;
  } else {
    cursor->row = 3;
    cursor->previous_row = 1;
  }
}

constexpr SettingsMenu kPrivateSettings = {SkipPrivateFirstRow, MovePastPrivateFirstRow, 0, {4, 7, 4}, 0, 3};
constexpr SettingsMenu kHostSettings = {SkipRankedThirdRow, MovePastRankedThirdRow, 1, {7, 3, 2}, 1, 4};

// Left (or its alternate) or right fired: the menu player's mapper.
bool SidePressed(Guest& g, uint32_t action, uint32_t alternate) {
  return Fired(g, action) || Fired(g, alternate);
}

}  // namespace

// SessionRoom::PrivateSettingsTick and HostSettingsTick (sub_82267290,
// sub_822676D8, pages 0 and 1).
void SessionRoomSettingsTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher,
                             const SettingsMenu& menu) {
  StackFrame frame(g.ctx, 160);
  MenuCursorUpdate(g, RoomCursor());
  if (menu.skip(RoomCursor())) {
    menu.skip_move(RoomCursor());
  }
  int32_t step = 0;  // 4 left, 3 right
  if (RoomCursor()->moved == 0 && SidePressed(g, kMenuLeft, kMenuLeftAlternate)) {
    step = 4;
  } else if (RoomCursor()->moved == 0 && SidePressed(g, kMenuRight, kMenuRightAlternate)) {
    step = 3;
  }
  if (step != 0) {
    const uint32_t row = uint32_t(int32_t(RoomCursor()->row));
    if (row != 3) {
      PlayMenuSound(g, 4);
    }
    if (row < 3) {
      u32_be& setting = room->settings[menu.first_setting + row];
      const int32_t count = int32_t(menu.counts[row]);
      setting = uint32_t(step == 4 ? PreviousRow(count, 0, int32_t(setting)) : NextRow(count, 0, int32_t(setting)));
    }
    StartTransition(RoomPages(), step, kNoPage, menu.page);
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    if (RoomCursor()->row == 3) {
      Word(Type12DialogWords::kDialog10Kind) = menu.wait_kind;
      QueueMessage(dispatcher, kMessageWaitNotice);
      online::ShowPage(RoomPages(), 7);
      room->pages_active = 0;
      room->unknown_9648 = 0;
      LeaderboardReadAroundPlayer(g, 0);
    } else {
      MoveCursorTo(RoomCursor(), 3);
      StartTransition(RoomPages(), 2, kNoPage, menu.page);
    }
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(RoomPages(), 28, kNoPage, 19);
  }
  if (RoomCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(RoomPages(), 2, kNoPage, menu.page);
  }
}

// SessionRoom::HostOptionsTick (sub_82266BE0, page 2): the host's room
// settings (game mode, race count, the on / off): accept on the last row
// applies them to the session (when on) and opens the room; cancel turns it
// on and moves there.
void SessionRoomHostOptionsTick(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 144);
  constexpr uint32_t kCounts[3] = {7, 3, 2};
  MenuCursorUpdate(g, RoomCursor());
  int32_t step = 0;  // 8 left, 7 right
  if (RoomCursor()->moved == 0 && SidePressed(g, kMenuLeft, kMenuLeftAlternate)) {
    step = 8;
  } else if (RoomCursor()->moved == 0 && SidePressed(g, kMenuRight, kMenuRightAlternate)) {
    step = 7;
  }
  if (step != 0) {
    PlayMenuSound(g, 4);
    const uint32_t row = uint32_t(int32_t(RoomCursor()->row));
    if (row < 3) {
      u32_be& setting = row == 2 ? room->toggle : room->settings[row + 1];
      const int32_t count = int32_t(kCounts[row]);
      setting = uint32_t(step == 8 ? PreviousRow(count, 0, int32_t(setting)) : NextRow(count, 0, int32_t(setting)));
    }
    StartTransition(RoomPages(), step, kNoPage, 2);
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    if (RoomCursor()->row == 2) {
      if (room->toggle == 0) {
        Word(kGameMode) = room->settings[1];
        Word(kRaceCount) = LeaderboardBoardOf(room->settings[2]);
        Word(kPropertyUnknown6D4C) = 0;
        network::SetSessionDetails(g);  // Network::SetSessionDetails
        network::ModifySession(g, Session(), uint32_t(Session()->flags));  // NetSession::Modify
        OnlineEventsNote(5);
        OnlineEventsNote(4);
      }
      SetUpList(room, 5, 8, 1, 0, 210, 221, 220);
      StartTransition(RoomPages(), 27, 17, 4);
      ResetCursor(RoomCursor(), 4);
      MoveCursorTo(RoomCursor(), 1);
    } else {
      room->toggle = 0;
      MoveCursorTo(RoomCursor(), 2);
      StartTransition(RoomPages(), 6, kNoPage, 2);
    }
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    if (!(RoomCursor()->row == 2 && room->toggle == 1)) {
      room->toggle = 1;
      MoveCursorTo(RoomCursor(), 2);
      StartTransition(RoomPages(), 6, kNoPage, 2);
    }
  }
  if (RoomCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(RoomPages(), 6, kNoPage, 2);
  }
}

// SessionRoom::SessionsTick (sub_82267B18, page 3): the private sessions'
// list: accept asks for the picked one's board (message 17), cancel goes
// back to the settings, X searches again (the wait notice kind 3), Y shows
// the host's profile card.
void SessionRoomSessionsTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 144);
  constexpr uint32_t kSearchAgain = 157;
  constexpr uint32_t kProfileCard = 160;
  if (room->session_count > 7) {
    MenuStepList(g, RoomCursor());
  } else {
    MenuCursorUpdate(g, RoomCursor());
  }
  if (MenuCursorPressed(g, RoomCursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    MenuCursor* cursor = RoomCursor();
    Word(kPickedSession) = uint32_t(int32_t(cursor->row));
    room->unknown_9640 = cursor->unknown_48;
    QueueMessage(dispatcher, kMessageBoard);
    ResetCursor(RoomCursor(), 0);
    room->pages_active = 0;
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(RoomPages(), 11, 1, 0);
    ResetCursor(RoomCursor(), 3);
    MoveCursorTo(RoomCursor(), PrivateMatch() ? 1 : 0);
  } else if (MenuCursorPressed(g, RoomCursor(), kSearchAgain)) {
    Word(Type12DialogWords::kDialog10Kind) = 3;
    QueueMessage(dispatcher, kMessageWaitNotice);
    online::ShowPage(RoomPages(), 7);
    room->pages_active = 0;
    room->unknown_9648 = 0;
    room->unknown_9712 = 1;
    LeaderboardReadAroundPlayer(g, 0);
  } else if (MenuCursorPressed(g, RoomCursor(), kProfileCard)) {
    const uint64_t user = LeaderboardRowValue64(uint32_t(int32_t(RoomCursor()->row)));
    system_library::ShowProfileCard(Word(kCardUser), user);  // Xbox Live: XShowGamerCardUI
  }
  if (RoomCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(RoomPages(), 12, kNoPage, 3);
  }
}

// ---- The online waits (pages 7 to 10): each answers once (unknown_9648).

// Page 7 (SessionRoom::WaitForRank, sub_82267E08): the player's rank read;
// then the search (page 11, private match) or hosting (page 12).
void SessionRoomWaitForRank(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  if (room->unknown_9648 != 0 || RequestPending()) {
    return;
  }
  if (RequestError(g) < 0) {
    sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
    PostAnswer(room, dispatcher, kMessageRequestFailed);
    return;
  }
  LeaderboardReadPlayerRank(g, 0);
  online::ShowPage(RoomPages(), MatchMenuRow() == 2 ? 12 : 11);
}

// Page 8 (SessionRoom::WaitForSearch, sub_82267F68): the search answered;
// the sessions found kept.
void SessionRoomWaitForSearch(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  if (room->unknown_9648 != 0 || RequestPending()) {
    return;
  }
  uint32_t answer = kMessageRequestFailed;
  if (RequestError(g) >= 0) {
    if (RequestError(g) < 0) {
      return;
    }
    const uint32_t found = At<StatsRows>(Word(kStatsRows))->unknown_0;
    if (found != 0) {
      room->session_count = int32_t(found);
      answer = kMessageRequestOk;
    }
  }
  PostAnswer(room, dispatcher, answer);
}

// Page 9 (SessionRoom::WaitForHosting, sub_82268248): the session hosted
// (the lobby's net state), or failed (the session's failure word, or 10
// seconds without the service).
void SessionRoomWaitForHosting(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  if (room->unknown_9648 != 0) {
    return;
  }
  uint32_t answer;
  if (Word(OnlineWords::kNetState) == kNetLobby) {
    answer = kMessageRequestOk;
  } else if (Session()->status_text != 0) {
    answer = kMessageRequestFailed;
  } else if (game::xapi::TickCount() - Word(kLastContact) > kServiceTimeout) {  // GetTickCount
    answer = kMessageRequestFailed;
  } else {
    return;
  }
  PostAnswer(room, dispatcher, answer);
}

// Page 10 (SessionRoom::WaitForJoin, sub_82268080): the messages read; the
// join fails after 10 seconds without the service, and has succeeded in the
// lobby (net state 4096).
void SessionRoomWaitForJoin(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  if (room->unknown_9648 != 0) {
    return;
  }
  network::Receive(g);                        // Network::Receive
  const uint32_t now = game::xapi::TickCount();  // GetTickCount
  if (now - Word(kLastContact) > kServiceTimeout) {
    Session()->status_text = 0;
    sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
    PostAnswer(room, dispatcher, kMessageRequestFailed);
    OnlineEventsNote(0);
    Word(0x8280F138) = 0;
    Word(0x8280F13C) = 0;
    Word(0x8280F140) = 0;
  }
  if (Word(OnlineWords::kNetState) == kNetLobby) {
    OnlineEventsNote(1);
    PostAnswer(room, dispatcher, kMessageRequestOk);
    room->unknown_9728 = 0;
  }
}

// Page 11 (SessionRoom::StartSearch, sub_82266240): a private match's
// search for sessions with its settings and the player's points range, page 8.
void SessionRoomStartSearch(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 144);
  const uint32_t player = Word(kPlayerEntryIndex);
  game::PlayersSignedInSlot(0);  // Players::SignedInSlot (its answer unused here)
  At<NetPlayers>(kJoinerPeerRecord)->address = 0;
  NetSession* session = Session();
  session->status_text = 0;
  Word(OnlineWords::kRanked) = Word(Type12Words::kPrivateMatch);
  Word(kGameMode) = room->settings[1];
  Word(kRaceCount) = LeaderboardBoardOf(room->settings[2]);
  Word(kPropertyUnknown6D4C) = 0;
  if (Word(OnlineWords::kRanked) == 1) {
    session->flags = session->flags & ~kSessionPrivateFlag;
  } else {
    session->flags = session->flags | kSessionPrivateFlag;
  }
  const uint32_t average = Word(kPlayerAverage);
  Word(kPropertyRanked) = average;
  const float points = float(average);
  *At<i32_be>(kSearchLow) = base::TruncateToInt32(points * kSearchLowScale);
  *At<i32_be>(kSearchHigh) = base::TruncateToInt32(points * kSearchHighScale);
  session->user = player;
  Word(kSearchSetting) = room->settings[0];
  sbx::online::NetStateSet(g, kNetSearching);  // Network::SetState
  online::ShowPage(RoomPages(), 8);
  room->pages_active = 0;
  room->unknown_9648 = 0;
}

// Page 12 (SessionRoom::StartHosting, sub_82266390): the host's session with
// its settings and the player's figures, name and online id, page 9. The
// name's bytes are packed (sign-extended) into the two 64-bit properties.
void SessionRoomStartHosting(Guest& g, SessionRoomScreen* room) {
  constexpr uint32_t kNameAt = 80;
  constexpr uint32_t kNameBytes = 16;
  StackFrame frame(g.ctx, 192);
  const uint32_t player = Word(kPlayerEntryIndex);
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  NetSession* session = Session();
  session->status_text = 0;
  if (Word(Type12Words::kPrivateMatch) == 1) {
    Word(OnlineWords::kRanked) = 1;
    session->flags = session->flags & ~kSessionPrivateFlag;
  } else {
    Word(OnlineWords::kRanked) = 0;
    session->flags = session->flags | kSessionPrivateFlag;
  }
  Word(kGameMode) = room->settings[1];
  const uint32_t races = LeaderboardBoardOf(room->settings[2]);
  NetPlayers* players = At<NetPlayers>(NetPlayers::kAddress);
  uint8_t* name = At<uint8_t>(frame.Local(kNameAt));
  for (uint32_t i = 0; i < kNameBytes; i++) {
    name[i] = 0;
  }
  Word(kRaceCount) = races;
  Word(kPropertyUnknown6D4C) = 0;
  *At<guest::be<uint64_t>>(kPropertyPoints) = uint64_t(SlotWord(players->unknown_332, slot));
  Word(kVoiceOn) = room->settings[3];
  *At<guest::be<uint64_t>>(kPropertyRaces) = uint64_t(SlotWord(players->unknown_348, slot));
  *At<guest::be<uint64_t>>(kPropertyWins) = uint64_t(SlotWord(players->unknown_364, slot));
  game::xapi::WideCharToMultiByte(g, 0u, SlotName(players, slot), -1, frame.Local(kNameAt), kNameBytes,
                                  nullptr);  // WideCharToMultiByte
  for (uint32_t half = 0; half < 2; half++) {
    uint64_t packed = 0;
    for (uint32_t i = 0; i < 8; i++) {
      packed = (packed << 8) + uint64_t(int64_t(int8_t(name[half * 8 + i])));
    }
    *At<guest::be<uint64_t>>(kPropertyName + 8 * half) = packed;
  }
  *At<guest::be<uint64_t>>(kPropertyUserId) = SlotId(players, slot);
  const uint32_t now = game::xapi::TickCount();  // GetTickCount
  session->user = player;
  Word(kLastContact) = now;
  *At<uint8_t>(kJoinerReady) = 0;
  sbx::online::NetStateSet(g, kNetHosting);  // Network::SetState
  online::ShowPage(RoomPages(), 9);
  room->pages_active = 0;
  room->unknown_9648 = 0;
}

// Page 13 (SessionRoom::JoinSession, sub_82268350): the picked session
// joined: the wait notice (kind 5), page 10, its info from the search's row.
void SessionRoomJoinSession(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  constexpr uint32_t kSessionInfoBytes = 60;
  const uint32_t player = Word(kPlayerEntryIndex);
  game::PlayersSignedInSlot(0);  // Players::SignedInSlot (its answer unused here)
  Word(Type12DialogWords::kDialog10Kind) = 5;
  QueueMessage(dispatcher, kMessageWaitNotice);
  online::ShowPage(RoomPages(), 10);
  room->pages_active = 0;
  room->unknown_9648 = 0;
  NetSession* session = Session();
  *At<uint8_t>(kJoinerReady) = 0;
  session->user = player;
  const uint32_t row = At<StatsRows>(Word(kStatsRows))->rows.address + Word(kPickedSession) * uint32_t(sizeof(StatsRow));
  renderer::Memcpy(g, AddressOf(session->info), row, kSessionInfoBytes);  // memcpy
  network::BeginSession(g, 0u);                                            // Network::BeginSession
}

// The match's race set up (SessionRoom::SetUpRace, sub_82266920): online
// play's versus kind (8), the session's course and route, the host's car
// first and the guest's (received) second, and race count x 2 + 3 stages.
void SessionRoomSetUpRace(Guest& g) {
  constexpr uint32_t kFrame = 19536;
  constexpr uint32_t kPlayOnline = 6;
  constexpr uint32_t kRaceModeVersus = 8;
  constexpr uint32_t kRouteByCourse = 48;
  constexpr uint32_t kCarBytes = 1880;
  constexpr uint32_t kCopyAt = 80;
  constexpr uint32_t kUnpackAt = 13680;
  constexpr float kStartSpeed = 0.0f;  // 0x82000A24
  StackFrame frame(g.ctx, kFrame);
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  race_setup::ClearStages(g, &At<RaceData>(Word(kRaceDataPointer))->stages);
  RaceData* race = At<RaceData>(Word(kRaceDataPointer));
  race->play_mode = kPlayOnline;
  At<RaceData>(Word(kRaceDataPointer))->race_mode = kRaceModeVersus;
  const uint32_t course_word = Word(kSessionCourse);
  const uint32_t course = course_word >= 1 && course_word <= 5 ? course_word : 0;
  game::race_setup::RaceSetRoute(g, course, kRouteByCourse);  // Race::SetRoute
  game::RaceDataSetCourseVariant(0);                      // RaceData::SetWord32
  const uint32_t hosting = Session()->hosting;
  // The local player's car (from the garage stage) or the other's (unpacked
  // from its three messages), added as the racer `side`.
  auto add_local = [&](uint32_t at, uint32_t side) {
    Car* car = At<Car>(frame.Local(at));
    race_setup::InitCar(g, car);
    SaveData* save = SaveDataOf(0);
    renderer::Memcpy(g, AddressOf(car), Word(Type12Words::kGarageStage) + 832, kCarBytes);  // memcpy
    car->unknown_3892 = save->options.unknown_0[5];
    RefreshCar(g, *car);
    game::race_setup::RaceAddRacer(g, car, side, float(double(kStartSpeed)), 0u);  // Race::AddRacer
  };
  auto add_received = [&](uint32_t at, uint32_t side) {
    const uint32_t unpacked = OnlineCarUnpack(g, At<Car>(frame.Local(kUnpackAt)));
    renderer::Memcpy(g, frame.Local(kCopyAt), unpacked, kCarBytes);  // memcpy
    Car* car = At<Car>(frame.Local(at));
    race_setup::InitCar(g, car);
    renderer::Memcpy(g, AddressOf(car), frame.Local(kCopyAt), kCarBytes);  // memcpy
    RefreshCar(g, *car);
    game::race_setup::RaceAddRacer(g, car, side, float(double(kStartSpeed)), 0u);  // Race::AddRacer
  };
  if (hosting != 0) {
    add_local(1968, 0);
    add_received(15568, 1);
  } else {
    add_received(9776, 1);
    add_local(5872, 0);
  }
  game::RaceDataSetWord59618(0u);  // RaceData::SetWord59618
  At<RaceData>(Word(kRaceDataPointer))->stages.unknown_808 = 1;
  const int32_t stages = int32_t(Word(kRaceCount) * 2) + 3;
  for (int32_t i = 0; i < stages; i++) {
    race = At<RaceData>(Word(kRaceDataPointer));
    race_setup::StagesAddRacer(&race->stages, 0, 2, -1);
    race = At<RaceData>(Word(kRaceDataPointer));
    race_setup::StagesAddRacer(&race->stages, 1, 2, -1);
    race = At<RaceData>(Word(kRaceDataPointer));
    game::race_setup::StagesSetRoute(g, &race->stages, course, kRouteByCourse, -1);  // Stages::SetRoute
    game::race_setup::AddStage(0u);                                          // Race::AddStage
  }
  game::race_setup::PlaceRacers(g);  // Race::PlaceRacers
}

// Page 18 (SessionRoom::StartRace, sub_82268450): the race asked for (27)
// and set up; the machine to state 10, the points unsent.
void SessionRoomStartRace(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 96);  // The original's, so SetUpRace's frame sits where it did.
  QueueMessage(dispatcher, kMessageRace);
  SessionRoomSetUpRace(g);
  room->base.machine.state = 10;
  room->base.unknown_9628 = 1;
  *At<i32_be>(kMatchPoints + 4) = -1;
}


// ---- The waiting room (pages 4 to 6)

namespace {

// The car's part the other console hasn't sent yet asked for (18 to 20) on
// the caller's frame; false when it has all three.
bool AskMissingCarPart(Guest& g, StackFrame& frame, const uint32_t at[3], uint32_t address) {
  uint8_t type;
  uint32_t record;
  if (Word(kPeerCarId) == kNoCarYet) {
    type = RoomMessage::kAskCarPartA;
    record = at[0];
  } else if (int32_t(Word(kPeerCarPartB)) == kNoPartYet) {
    type = RoomMessage::kAskCarPartB;
    record = at[1];
  } else if (int32_t(Word(kPeerCarPartC)) == kNoPartYet) {
    type = RoomMessage::kAskCarPartC;
    record = at[2];
  } else {
    return false;
  }
  network::SendReliable(g, MessageAt(frame, record, type), address);
  return true;
}

// The session's other player (the first linked console's record): its
// profile name, online id and points kept as the opponent (OnlineSession::Set).
void KeepOpponent(Guest& g, StackFrame& frame, NetPlayers* peer) {
  constexpr uint32_t kNameAt = 80;
  constexpr uint32_t kNameBytes = 256;
  game::xapi::WideCharToMultiByte(g, 0u, AddressOf(peer->names[0]), -1, frame.Local(kNameAt), kNameBytes,
                                  nullptr);  // WideCharToMultiByte
  OnlineSessionSet(At<uint8_t>(frame.Local(kNameAt)), uint64_t(peer->user_ids[0]),
                   uint32_t(peer->unknown_332[0]));
}

}  // namespace

// Page 4 (SessionRoom::HostRoomTick, sub_8226CBB8): the host's waiting room:
// both cards; the guest's car asked for until all its parts are in, then its
// ready state shown (transitions 21 and 22); a guest leaving (22 then 24, or
// 24) or joining (23). Rows: 0 start (once the guest is ready; Xbox Live:
// the ranked match's start or the private one's ready check), 1 back to the
// online menu, 2 the settings, 3 invite friends (ranked, alone), 4 leave
// (the question, kind 1). Cancel moves to 4, Y the guest's profile card.
void SessionRoomHostRoomTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  constexpr uint32_t kProfileCard = 160;
  static constexpr uint32_t kAskAt[3] = {336, 1616, 2896};
  StackFrame frame(g.ctx, 4320);
  MenuCursorUpdate(g, RoomCursor());
  SessionRoomShowHostCard(g, 1, 1);
  if (HasPeer()) {
    SessionRoomShowGuestCard(g, 0, 1);
  }
  const uint32_t ready = Word(kGuestReady);
  bool handled = false;
  if (ready == 1 && room->unknown_9716 == 0 && room->unknown_9708 == 1) {
    // A guest whose addon car isn't here (or not the same) can't be taken as ready.
    if (!AskMissingCarPart(g, frame, kAskAt, FirstPeerAddress()) && hooks::online_cars::PeerCarReady(kPeerCarId)) {
      room->unknown_9716 = 1;
      StartTransition(RoomPages(), 21, kNoPage, 4);
    }
    handled = true;
  } else if (ready == 0 && room->unknown_9716 == 1 && room->unknown_9708 == 1) {
    room->unknown_9716 = 0;
    StartTransition(RoomPages(), 22, kNoPage, 4);
    handled = true;
  }
  if (!handled) {
    if (!HasPeer()) {
      if (room->unknown_9716 == 1) {
        room->unknown_9716 = 0;
        room->unknown_9708 = 0;
        Word(kGuestReady) = 0;
        StartTransition(RoomPages(), 22, 24, 4);
        ShowOneButton(g);
      } else if (room->unknown_9708 == 1) {
        room->unknown_9708 = 0;
        StartTransition(RoomPages(), 24, kNoPage, 4);
        ShowOneButton(g);
      }
    } else if (room->unknown_9708 == 0) {
      room->unknown_9708 = 1;
      OnlineEventsNote(4);
      OnlineEventsNote(1);
      OnlineEventsNote(6);
      ShowTwoButtons(g, 2, 8);
      StartTransition(RoomPages(), 23, kNoPage, 4);
    }
  }
  if (MenuCursorPressed(g, RoomCursor(), kMenuAccept)) {
    switch (uint32_t(int32_t(RoomCursor()->row))) {
      case 0:
        if (room->unknown_9716 == 1) {
          KeepOpponent(g, frame, Peers()->first);
          if (Word(OnlineWords::kRanked) == 1) {
            network::SendStart(g);  // Network::SendStart
          } else {
            network::SendReadyCheck(g);  // Network::SendReadyCheck
          }
          PlayMenuSound(g, 0);
          StartTransition(RoomPages(), 28, kNoPage, 18);
        } else {
          PlayMenuSound(g, 3);
        }
        break;
      case 1:
        room->back_to_lobby = 1;
        StartTransition(RoomPages(), 28, kNoPage, 19);
        PlayMenuSound(g, 0);
        break;
      case 2:
        SetUpList(room, 3, 6, 0, 0, 177, 136, 135);
        StartTransition(RoomPages(), 26, 1, 2);
        ResetCursor(RoomCursor(), 2);
        PlayMenuSound(g, 0);
        break;
      case 3:
        if (room->unknown_9708 == 0 && Word(OnlineWords::kRanked) == 1) {
          PlayMenuSound(g, 0);
          system_library::ShowFriends(Word(kPlayerEntryIndex));  // Network::ShowFriends
        } else {
          PlayMenuSound(g, 3);
        }
        break;
      case 4:
        Word(Type12DialogWords::kDialog13Kind) = 1;
        QueueMessage(dispatcher, kMessageQuestion);
        ShowTwoButtons(g, 1, 1);
        room->pages_active = 0;
        PlayMenuSound(g, 0);
        break;
      default:
        break;
    }
  } else if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    if (RoomCursor()->row != 4) {
      MoveCursorTo(RoomCursor(), 4);
      StartTransition(RoomPages(), 17, kNoPage, 4);
    }
  }
  if (MenuCursorPressed(g, RoomCursor(), kProfileCard) && room->unknown_9708 == 1) {
    system_library::ShowProfileCard(
        Word(kCardUser), uint64_t(Peers()->first->user_ids[0]));  // Xbox Live: XShowGamerCardUI
  }
  if (RoomCursor()->moved != 0) {
    // The row change, after the ready transition under way when there is one.
    PlayMenuSound(g, 4);
    ScreenPages* pages = RoomPages();
    const int32_t running = pages->pending;
    if (running == 21 || running == 22 || running == 23 || running == 24) {
      StartTransition(pages, running, 18, 4);
    } else {
      StartTransition(pages, 18, kNoPage, 4);
    }
  }
}

// Page 5 (SessionRoom::GuestRoomTick, sub_8226C930): the guest's waiting
// room: both cards and the rules. Rows: 0 ready (transition 19, page 6),
// 1 back to the online menu, 2 leave (the question, kind 2). Cancel moves to
// 2, Y the host's profile card. When the host has gone the session ends.
void SessionRoomGuestRoomTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  constexpr uint32_t kProfileCard = 160;
  StackFrame frame(g.ctx, 128);
  if (Session()->status_text != 0) {
    LeaveEndedSession(g);
    return;
  }
  MenuCursorUpdate(g, RoomCursor());
  SessionRoomShowGuestCard(g, 1, 1);
  SessionRoomShowHostCard(g, 0, 1);
  SessionRoomShowRules(g);
  if (MenuCursorPressed(g, RoomCursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    switch (uint32_t(int32_t(RoomCursor()->row))) {
      case 0:
        StartTransition(RoomPages(), 19, kNoPage, 6);
        break;
      case 1:
        room->back_to_lobby = 1;
        StartTransition(RoomPages(), 28, kNoPage, 19);
        break;
      case 2:
        Word(Type12DialogWords::kDialog13Kind) = 2;
        QueueMessage(dispatcher, kMessageQuestion);
        ShowTwoButtons(g, 1, 1);
        room->pages_active = 0;
        break;
      default:
        break;
    }
  }
  if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    if (RoomCursor()->row != 2) {
      MoveCursorTo(RoomCursor(), 2);
      StartTransition(RoomPages(), 17, kNoPage, 5);
    }
  } else if (MenuCursorPressed(g, RoomCursor(), kProfileCard)) {
    system_library::ShowProfileCard(
        Word(kCardUser),
        uint64_t(At<NetPlayers>(kJoinerPeerRecord)->user_ids[0]));  // Xbox Live: XShowGamerCardUI
  }
  if (RoomCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(RoomPages(), 18, kNoPage, 5);
  }
}

// Page 6 (SessionRoom::GuestReadyTick, sub_8226D320): the guest ready: at
// the race's start (net state 4102) the host kept as the opponent and the
// room left; else its car's parts asked for until in, then ready sent once
// (message 16, while the joiner's wait is on); cancel sends not ready (17)
// and goes back (transition 20); Y the host's profile card.
void SessionRoomGuestReadyTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  constexpr uint32_t kProfileCard = 160;
  static constexpr uint32_t kAskAt[3] = {4176, 336, 1616};
  constexpr uint32_t kReadyAt = 2896;
  constexpr uint32_t kNotReadyAt = 5456;
  (void)dispatcher;
  StackFrame frame(g.ctx, 6768);
  if (Session()->status_text != 0) {
    LeaveEndedSession(g);
    return;
  }
  SessionRoomShowGuestCard(g, 1, 1);
  SessionRoomShowHostCard(g, 0, 1);
  SessionRoomShowRules(g);
  NetPlayers* host = At<NetPlayers>(kJoinerPeerRecord);
  if (Word(OnlineWords::kNetState) == kNetStart) {
    KeepOpponent(g, frame, host);
    StartTransition(RoomPages(), 28, kNoPage, 18);
    return;
  }
  if (AskMissingCarPart(g, frame, kAskAt, host->address)) {
    return;
  }
  // The host's addon car isn't here (or not the same): no ready (a notice says why).
  if (!hooks::online_cars::PeerCarReady(kPeerCarId)) {
    return;
  }
  if (Word(kGuestReady) == 0) {
    if (int32_t(Word(kJoinerWait)) != -1) {
      network::SendReliable(g, MessageAt(frame, kReadyAt, RoomMessage::kReady), host->address);
      Word(kGuestReady) = 1;
    }
    return;
  }
  if (MenuCursorPressed(g, RoomCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    network::SendReliable(g, MessageAt(frame, kNotReadyAt, RoomMessage::kNotReady), host->address);
    Word(kGuestReady) = 0;
    StartTransition(RoomPages(), 20, kNoPage, 5);
  } else if (MenuCursorPressed(g, RoomCursor(), kProfileCard)) {
    system_library::ShowProfileCard(Word(kCardUser),
                                    uint64_t(host->user_ids[0]));  // Xbox Live: XShowGamerCardUI
  }
}

// ---- The room's messages to the other console, by the online events
// (SessionRoom::Events, sub_8226ED80, each tick): the pending events posted
// once the last is handled (the lobby status every second), then the event
// handled: the car's three parts, the course, the rules, the status.

namespace {

constexpr uint32_t kEventFirst = 0x8280F134;
constexpr uint32_t kEventPending[3] = {0x8280F138, 0x8280F13C, 0x8280F140};
constexpr uint32_t kEventNotes[3] = {1, 4, 5};
constexpr uint32_t kStatusAsked = 0x826B7400;  // Set by the network layer.
constexpr uint32_t kEventStatus = 0x8280F144;
constexpr uint32_t kStatusTicks = 30;
constexpr uint32_t kTicksMax = 92;

// The address the room's messages go to: the first linked console on the
// host (none when there is none), the host on the guest.
bool OtherConsole(uint32_t* address) {
  if (Session()->hosting == 1) {
    if (!HasPeer()) {
      return false;
    }
    *address = FirstPeerAddress();
    return true;
  }
  *address = JoinerAddress();
  return true;
}

// A car message's header: the sender's console and player online ids, as
// bytes (unaligned) from the message's +3.
void CarMessageHeader(NetMessage* message, uint8_t type, uint32_t slot) {
  const NetPlayers* local = At<NetPlayers>(NetPlayers::kAddress);
  message->type = type;
  StoreU64Bytes(message->payload, LoadU64Bytes(local->machine_id));
  StoreU64Bytes(message->payload + 8, SlotId(local, slot));
}

}  // namespace

// The car's first part (SessionRoom::SendCarPartA, sub_8226E578): its ids,
// settings, decals and set-up packed as OnlineCar::Unpack reads them (the
// two bytes after the third word's halves are the frame's).
void SessionRoomSendCarPartA(Guest& g) {
  constexpr uint32_t kCarAt = 2128;
  constexpr uint32_t kPackAt = 80;
  constexpr uint32_t kMessageAt = 848;
  constexpr uint32_t kCarBytes = 1880;
  constexpr uint32_t kPartBytes = 760;
  StackFrame frame(g.ctx, 4032);
  renderer::Memcpy(g, frame.Local(kCarAt), Word(Type12Words::kGarageStage) + 832, kCarBytes);  // memcpy
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  const uint8_t* car = At<uint8_t>(frame.Local(kCarAt));
  uint8_t* pack = At<uint8_t>(frame.Local(kPackAt));
  std::memcpy(pack + 0, car + 0, 6);   // Three halves
  std::memcpy(pack + 6, car + 8, 4);   // The third word as two halves
  std::memcpy(pack + 12, car + 12, 4);
  renderer::Memcpy(g, frame.Local(kPackAt + 16), frame.Local(kCarAt + 16), 80u);  // memcpy: the settings
  renderer::Memcpy(g, frame.Local(kPackAt + 96), frame.Local(kCarAt + 96), 192u);  // memcpy: decals 96
  std::memcpy(pack + 288, car + 1568, 16);
  renderer::Memcpy(g, frame.Local(kPackAt + 364), frame.Local(kCarAt + 1644), 236u);  // memcpy: the set-up
  std::memcpy(pack + 304, car + 1584, 60);
  std::memcpy(pack + 600, car + 288, 160);
  // SBX's car key first (reliable): an addon car goes as its base car's id
  // with its key, a stock car with none (hooks/online_cars.h). In the frame's
  // unused words between the message and the car.
  constexpr uint32_t kKeyAt = 1640;
  NetMessage* key = At<NetMessage>(frame.Local(kKeyAt));
  CarMessageHeader(key, hooks::online_cars::kCarKeyMessage, slot);
  const uint32_t car_id = uint32_t(LoadU16Bytes(pack + 12)) << 16 | LoadU16Bytes(pack + 14);
  const uint32_t sent_id = hooks::online_cars::PrepareCarKey(car_id, key->payload + 16);
  StoreU16Bytes(pack + 12, uint16_t(sent_id >> 16));
  StoreU16Bytes(pack + 14, uint16_t(sent_id));
  NetMessage* message = At<NetMessage>(frame.Local(kMessageAt));
  CarMessageHeader(message, RoomMessage::kCarPartA, slot);
  renderer::Memcpy(g, frame.Local(kMessageAt + 19), frame.Local(kPackAt), kPartBytes);  // memcpy
  uint32_t address = 0;
  if (OtherConsole(&address)) {
    network::SendReliable(g, key, address);
    network::Send(g, message, address);
  }
}

// The car's second part (SendCarPartB, sub_8226E778): its paint layers.
void SessionRoomSendCarPartB(Guest& g) {
  constexpr uint32_t kCarAt = 1840;
  constexpr uint32_t kPackAt = 80;
  constexpr uint32_t kMessageAt = 560;
  constexpr uint32_t kCarBytes = 1880;
  constexpr uint32_t kPartBytes = 480;
  StackFrame frame(g.ctx, 3744);
  renderer::Memcpy(g, frame.Local(kCarAt), Word(Type12Words::kGarageStage) + 832, kCarBytes);  // memcpy
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  game::crt::FillMemory(frame.Local(kPackAt), 0u, kPartBytes);  // memset
  for (uint32_t i = 0; i < 160; i += 32) {
    renderer::Memcpy(g, frame.Local(kPackAt + i), frame.Local(kCarAt + 448 + i), 32u);  // memcpy
    renderer::Memcpy(g, frame.Local(kPackAt + 160 + i), frame.Local(kCarAt + 608 + i), 32u);  // memcpy
  }
  std::memcpy(At<uint8_t>(frame.Local(kPackAt + 320)), At<uint8_t>(frame.Local(kCarAt + 768)), 160);
  NetMessage* message = At<NetMessage>(frame.Local(kMessageAt));
  CarMessageHeader(message, RoomMessage::kCarPartB, slot);
  renderer::Memcpy(g, frame.Local(kMessageAt + 19), frame.Local(kPackAt), kPartBytes);  // memcpy
  uint32_t address = 0;
  if (OtherConsole(&address)) {
    network::Send(g, message, address);
  }
}

// The car's third part (SendCarPartC, sub_8226E920): its decal layers.
void SessionRoomSendCarPartC(Guest& g) {
  constexpr uint32_t kCarAt = 2000;
  constexpr uint32_t kPackAt = 1360;
  constexpr uint32_t kMessageAt = 80;
  constexpr uint32_t kCarBytes = 1880;
  constexpr uint32_t kPartBytes = 640;
  StackFrame frame(g.ctx, 3904);
  renderer::Memcpy(g, frame.Local(kCarAt), Word(Type12Words::kGarageStage) + 832, kCarBytes);  // memcpy
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  game::crt::FillMemory(frame.Local(kPackAt), 0u, kPartBytes);  // memset
  std::memcpy(At<uint8_t>(frame.Local(kPackAt)), At<uint8_t>(frame.Local(kCarAt + 928)), 160);
  std::memcpy(At<uint8_t>(frame.Local(kPackAt + 160)), At<uint8_t>(frame.Local(kCarAt + 1088)), 160);
  for (uint32_t i = 0; i < 160; i += 32) {
    renderer::Memcpy(g, frame.Local(kPackAt + 320 + i), frame.Local(kCarAt + 1248 + i), 32u);  // memcpy
    renderer::Memcpy(g, frame.Local(kPackAt + 480 + i), frame.Local(kCarAt + 1408 + i), 32u);  // memcpy
  }
  NetMessage* message = At<NetMessage>(frame.Local(kMessageAt));
  CarMessageHeader(message, RoomMessage::kCarPartC, slot);
  renderer::Memcpy(g, frame.Local(kMessageAt + 19), frame.Local(kPackAt), kPartBytes);  // memcpy
  uint32_t address = 0;
  if (OtherConsole(&address)) {
    network::Send(g, message, address);
  }
}

// The course (SendCourse, sub_8226EAF0, the host's): game mode 6 picks one
// of six at random; kept and sent.
void SessionRoomSendCourse(Guest& g) {
  StackFrame frame(g.ctx, 1376);
  if (Session()->hosting != 1 || !HasPeer()) {
    return;
  }
  NetMessage* message = MessageAt(frame, 80, RoomMessage::kCourse);
  uint32_t course = Word(kGameMode);
  if (course == 6) {
    course = uint32_t(game::Random() % 6);  // rand
  }
  Word(kSessionCourse) = course;
  message->payload[0] = uint8_t(course);
  network::SendReliable(g, message, FirstPeerAddress());
}

// The rules (SendRules, sub_8226EBD8, the host's): game mode, race count and
// the third setting.
void SessionRoomSendRules(Guest& g) {
  StackFrame frame(g.ctx, 1376);
  if (Session()->hosting != 1 || !HasPeer()) {
    return;
  }
  NetMessage* message = MessageAt(frame, 80, RoomMessage::kRules);
  message->payload[0] = uint8_t(Word(kGameMode));
  message->payload[1] = uint8_t(Word(kRaceCount));
  message->payload[2] = uint8_t(Word(kPropertyUnknown6D4C));
  network::SendReliable(g, message, FirstPeerAddress());
}

// The lobby status (SendStatus, sub_8226EC90): the player's status word, to
// a console that has an address.
void SessionRoomSendStatus(Guest& g) {
  StackFrame frame(g.ctx, 1376);
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  NetMessage* message = MessageAt(frame, 80, RoomMessage::kLobbyStatus);
  message->payload[0] = uint8_t(SlotWord(At<NetPlayers>(NetPlayers::kAddress)->talk_privileges, slot));
  uint32_t address = 0;
  if (Session()->hosting == 1) {
    if (!HasPeer()) {
      return;
    }
    address = FirstPeerAddress();
  } else {
    address = JoinerAddress();
  }
  if (address != 0) {
    network::SendReliable(g, message, address);
  }
}

void SessionRoomEvents(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 112);
  if (Word(kEventFirst) == 0) {
    bool noted = false;
    for (int i = 0; i < 3 && !noted; i++) {
      if (Word(kEventPending[i]) == 1) {
        Word(kEventPending[i]) = 0;
        OnlineEventsNote(kEventNotes[i]);
        noted = true;
      }
    }
    if (!noted && (Word(kStatusAsked) == 1 || Word(kEventStatus) == 1 || room->unknown_9728 % kStatusTicks == 0)) {
      Word(kStatusAsked) = 0;
      Word(kEventStatus) = 0;
      OnlineEventsNote(6);
    }
    if (room->unknown_9728 < kTicksMax) {
      room->unknown_9728 = room->unknown_9728 + 1;
    }
  }
  switch (Word(kEventFirst)) {
    case 0:
      if (Word(kPartAsked[0]) == 1) {
        Word(kPartAsked[0]) = 0;
        SessionRoomSendCarPartA(g);
      } else if (Word(kPartAsked[1]) == 1) {
        Word(kPartAsked[1]) = 0;
        SessionRoomSendCarPartB(g);
      } else if (Word(kPartAsked[2]) == 1) {
        Word(kPartAsked[2]) = 0;
        SessionRoomSendCarPartC(g);
      }
      break;
    case 1:
      SessionRoomSendCarPartA(g);
      OnlineEventsNote(0);
      OnlineEventsNote(2);
      break;
    case 2:
      SessionRoomSendCarPartB(g);
      OnlineEventsNote(0);
      OnlineEventsNote(3);
      break;
    case 3:
      SessionRoomSendCarPartC(g);
      OnlineEventsNote(0);
      break;
    case 4:
      if (int32_t(Word(kHostWait)) != -1) {
        SessionRoomSendCourse(g);
        OnlineEventsNote(0);
      }
      break;
    case 5:
      if (int32_t(Word(kHostWait)) != -1) {
        SessionRoomSendRules(g);
        OnlineEventsNote(0);
      }
      break;
    case 6: {
      const uint32_t hosting = Session()->hosting;
      if ((int32_t(Word(kHostWait)) != -1 && hosting == 1) || (int32_t(Word(kJoinerWait)) != -1 && hosting == 0)) {
        SessionRoomSendStatus(g);
        OnlineEventsNote(0);
      }
      break;
    }
    default:
      break;
  }
}

// ---- The machine's tick, draw and set-up

// SessionRoom::Tick (sub_8226D778, the run state's message 1): the events,
// then the page's tick (pages 0 to 6, 13, 18 while the pages run; 14 to 17
// open the notice (kinds 5, 2, 3, 4), 19 asks for the leave (27)); the
// online waits (7 to 12) while they don't.
void SessionRoomTick(Guest& g, SessionRoomScreen* room, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  SessionRoomEvents(g, room);
  const uint32_t page = uint32_t(RoomPages()->page);
  if (room->pages_active == 1) {
    switch (page) {
      case 0: SessionRoomSettingsTick(g, room, dispatcher, kPrivateSettings); break;
      case 1: SessionRoomSettingsTick(g, room, dispatcher, kHostSettings); break;
      case 2: SessionRoomHostOptionsTick(g, room); break;
      case 3: SessionRoomSessionsTick(g, room, dispatcher); break;
      case 4: SessionRoomHostRoomTick(g, room, dispatcher); break;
      case 5: SessionRoomGuestRoomTick(g, room, dispatcher); break;
      case 6: SessionRoomGuestReadyTick(g, room, dispatcher); break;
      case 13: SessionRoomJoinSession(g, room, dispatcher); break;
      case 14:
      case 15:
      case 16:
      case 17: {
        constexpr uint32_t kKinds[] = {5, 2, 3, 4};
        Word(Type12DialogWords::kDialog12Kind) = kKinds[page - 14];
        QueueMessage(dispatcher, kMessageNotice);
        room->pages_active = 0;
        break;
      }
      case 18: SessionRoomStartRace(g, room, dispatcher); break;
      case 19: QueueMessage(dispatcher, kMessageRace); break;
      default: break;
    }
    return;
  }
  switch (int32_t(page)) {
    case 7: SessionRoomWaitForRank(g, room, dispatcher); break;
    case 8: SessionRoomWaitForSearch(g, room, dispatcher); break;
    case 9: SessionRoomWaitForHosting(g, room, dispatcher); break;
    case 10: SessionRoomWaitForJoin(g, room, dispatcher); break;
    case 11: SessionRoomStartSearch(g, room); break;
    case 12: SessionRoomStartHosting(g, room); break;
    default: break;
  }
}

// SessionRoom::Draw (sub_8226D9E0, the run state's message 0): the running
// transition (0 to 28) to its end, else the movie run (not on pages 18 and
// 19).
void SessionRoomDraw(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RoomMovie();
  ScreenPages* pages = RoomPages();
  u32_be* started = &pages->unknown_24;
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (pages->page != 19 && pages->page != 18) {
      RunUiMovie(g, movie);
    }
    return;
  }
  bool ended;
  switch (uint32_t(transition)) {
    case 0: ended = SessionRoomIntroSettings(g, room, started); break;
    case 1: ended = SessionRoomShowRows(g, room, started); break;
    case 2: ended = SessionRoomMenuRowChange(g, room, started); break;
    case 3:
    case 4: ended = SessionRoomEditSetting(g, room, started, 1); break;
    case 5: ended = SessionRoomShowHostRows(g, room, started); break;
    case 6: ended = SessionRoomHostRowChange(g, room, started); break;
    case 7: ended = SessionRoomEditHostSetting(g, room, started, 1); break;
    case 8: ended = SessionRoomEditHostSetting(g, room, started, 0); break;
    case 9: ended = SessionRoomIntroSessions(g, room, started); break;
    case 10: ended = SessionRoomShowSessionRows(g, started); break;
    case 11: ended = SessionRoomBackToMenu(g, room, started); break;
    case 12: ended = SessionRoomSessionRowChange(g, room, started); break;
    case 13: ended = SessionRoomToRoom(g, room, started, true); break;
    case 14: ended = SessionRoomIntroRoom(g, room, started, true); break;
    case 15: ended = SessionRoomToRoom(g, room, started, false); break;
    case 16: ended = SessionRoomIntroRoom(g, room, started, false); break;
    case 17: ended = SessionRoomShowHostTabs(g, room, started); break;
    case 18: ended = SessionRoomHostTabChange(g, room, started); break;
    case 19: ended = SessionRoomGrayTabs(g, started); break;
    case 20: ended = SessionRoomLightTabs(g, started); break;
    case 21: ended = SessionRoomLightFirstTab(g, room, started); break;
    case 22: ended = SessionRoomGrayFirstTab(g, room, started); break;
    case 23: ended = SessionRoomGuestJoined(g, room, started); break;
    case 24: ended = SessionRoomGuestLeft(g, room, started); break;
    case 25: ended = SessionRoomIntroHostSettings(g, room, started); break;
    case 26: ended = SessionRoomToHostSettings(g, room, started); break;
    case 27: ended = SessionRoomToRoomFromSettings(g, room, started); break;
    case 28: ended = SessionRoomFadeOut(g, started); break;
    default: ended = true; break;
  }
  if (ended) {
    FinishTransition(RoomPages());
  }
}

namespace {

constexpr uint32_t kInitFrame = 592;
constexpr Transition kRoomTransitions[] = {
    {5, 27, 0x82267018, 8},  // FinishMovie
    {8, 3, 0x82267058, 0},   // Closed
    {9, 13, 0x822668D0, 0},  // Open
    {5, 38, 0x8226A7A8, 0},  // Answer
    {5, 39, 0x822661D0, 0},  // Accept open
    {5, 40, 0x822661E0, 0},  // Accept closed
    {5, 44, 0x822661F0, 0},  // OnRematch
};
constexpr FunctorSlots kRoomSlots[] = {{292, 324}, {260, 484}, {196, 420}, {132, 356},
                                       {164, 388}, {228, 452}, {100, 516}};

}  // namespace

// Type12Screen7::InitStates (sub_8226C178): the common transitions (id 7),
// then its own, on the original's frame.
void InitSessionRoom(Guest& g, SessionRoomScreen* room) {
  StackFrame frame(g.ctx, kInitFrame);
  AddType12CommonTransitions(g, &room->base.machine, 7, AddressOf(room));
  AddTransitionsOnFrame(g, &room->base.machine, AddressOf(room), kRoomTransitions, kRoomSlots, kCallerFrame);
}

}  // namespace game

using game::MessageDispatcher;
using game::SessionRoomScreen;
using guest::At;

namespace {
SessionRoomScreen* RoomAt(uint32_t address) { return At<SessionRoomScreen>(address); }
}  // namespace

extern "C" GUEST_FUNC(sub_822661C0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822661C0)
  game::UiMoviesOpen(g, game::kSessionRoomMovie, game::kSessionRoomAsset);
}

extern "C" GUEST_FUNC(sub_82266620) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82266620)
  game::SessionRoomCreate(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822667D0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822667D0)
  game::SessionRoomDestroy(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82266878) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82266878)
  game::SessionRoomWaitForMovie(RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822668D0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822668D0)
  game::SessionRoomOpen(RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82267018) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82267018)
  game::SessionRoomFinishMovie(g);
}

extern "C" GUEST_FUNC(sub_82267058) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82267058)
  game::SessionRoomClosed(RoomAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822670E0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822670E0)
  game::SessionRoomLeave(g, RoomAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822661F0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822661F0)
  game::SessionRoomOnRematch(RoomAt(ctx.r3.u32));
}

// Messages 39 and 40: accept goes on, or not.
extern "C" GUEST_FUNC(sub_822661D0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822661D0)
  RoomAt(ctx.r3.u32)->accept_open = 1;
}

extern "C" GUEST_FUNC(sub_822661E0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822661E0)
  RoomAt(ctx.r3.u32)->accept_open = 0;
}

// ---- The list cursor and the frame's buttons

using namespace game;

// r3 the lobby (unread), r4 the count, r5 the first row, r6 the row.
extern "C" GUEST_FUNC(sub_8226DC48) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DC48)
  (void)g;
  ctx.r3.s64 = NextRow(ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_8226DC60) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DC60)
  (void)g;
  ctx.r3.s64 = PreviousRow(ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

// r4 a course: its name's string.
extern "C" GUEST_FUNC(sub_8226DC78) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DC78)
  (void)g;
  ctx.r3.s64 = ctx.r4.s32 + 417;
}

// r4 the kind, r5 the variant.
extern "C" GUEST_FUNC(sub_8226DC80) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DC80)
  (void)g;
  ctx.r3.u64 = KindString(ctx.r4.s32, ctx.r5.s32, ctx.r1.u32 - 32);
}

// r4 0 or 1: 1 and 0 (a setting's on/off picture), from a table below the
// stack pointer as the original keeps it.
extern "C" GUEST_FUNC(sub_8226DCE0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DCE0)
  (void)g;
  u32_be* table = At<u32_be>(ctx.r1.u32 - 16);
  table[0] = 1;
  table[1] = 0;
  ctx.r3.u64 = *At<u32_be>(ctx.r1.u32 - 16 + (ctx.r4.u32 << 2));
}

// r3 the lobby, r4 1: also the previous row's.
extern "C" GUEST_FUNC(sub_8226DD00) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DD00)
  (void)g;
  FinishCursorAnimations(g, At<SessionRoomScreen>(ctx.r3.u32), ctx.r4.s32 == 1);
}

extern "C" GUEST_FUNC(sub_8226DD78) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DD78)
  (void)g;
  ShowCursorMove(g, At<SessionRoomScreen>(ctx.r3.u32), ctx.r4.s32 == 1);
}

extern "C" GUEST_FUNC(sub_8226DED8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DED8)
  (void)g;
  ShowHostPicture(g);
}

extern "C" GUEST_FUNC(sub_8226DF38) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DF38)
  (void)g;
  ShowOneButton(g);
}

extern "C" GUEST_FUNC(sub_8226DFE0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226DFE0)
  (void)g;
  ShowTwoButtons(g, 1, 1);
}

extern "C" GUEST_FUNC(sub_8226E0B0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226E0B0)
  (void)g;
  ShowTwoButtons(g, 2, 8);
}

extern "C" GUEST_FUNC(sub_8226E180) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226E180)
  (void)g;
  ShowThreeButtons(g);
}

// ---- The session room's pages, steps and messages

namespace {
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

extern "C" GUEST_FUNC(sub_8226C178) {  // InitStates
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226C178)
  InitSessionRoom(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226A248) {  // Start
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226A248)
  SessionRoomStart(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226A7A8) {  // Answer (message 38)
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226A7A8)
  SessionRoomAnswer(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226D778) {  // Tick
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226D778)
  SessionRoomTick(g, RoomAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8226D9E0) {  // Draw
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226D9E0)
  SessionRoomDraw(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226ED80) {  // Events
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226ED80)
  SessionRoomEvents(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822671A0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822671A0)
  SessionRoomSetUpFrame(g);
}

extern "C" GUEST_FUNC(sub_82266920) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82266920)
  SessionRoomSetUpRace(g);
}

// The page ticks: r3 the room, r4 the dispatcher.
#define SBX_ROOM_PAGE(name, call)          \
  extern "C" GUEST_FUNC(name) {            \
    SBX_ONLINE_SCREENS_FALLBACK(name)      \
    SessionRoomScreen* room = RoomAt(ctx.r3.u32); \
    MessageDispatcher* dispatcher = DispatcherAt(ctx.r4.u32); \
    (void)dispatcher;                      \
    call;                                  \
  }
SBX_ROOM_PAGE(sub_82267290, SessionRoomSettingsTick(g, room, dispatcher, kPrivateSettings))
SBX_ROOM_PAGE(sub_822676D8, SessionRoomSettingsTick(g, room, dispatcher, kHostSettings))
SBX_ROOM_PAGE(sub_82266BE0, SessionRoomHostOptionsTick(g, room))
SBX_ROOM_PAGE(sub_82267B18, SessionRoomSessionsTick(g, room, dispatcher))
SBX_ROOM_PAGE(sub_8226CBB8, SessionRoomHostRoomTick(g, room, dispatcher))
SBX_ROOM_PAGE(sub_8226C930, SessionRoomGuestRoomTick(g, room, dispatcher))
SBX_ROOM_PAGE(sub_8226D320, SessionRoomGuestReadyTick(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82267E08, SessionRoomWaitForRank(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82267F68, SessionRoomWaitForSearch(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82268248, SessionRoomWaitForHosting(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82268080, SessionRoomWaitForJoin(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82266240, SessionRoomStartSearch(g, room))
SBX_ROOM_PAGE(sub_82266390, SessionRoomStartHosting(g, room))
SBX_ROOM_PAGE(sub_82268350, SessionRoomJoinSession(g, room, dispatcher))
SBX_ROOM_PAGE(sub_82268450, SessionRoomStartRace(g, room, dispatcher))
#undef SBX_ROOM_PAGE

// The transitions: r3 the room, r4 the started word; r3 1 once ended.
#define SBX_ROOM_STEP(name, call)                   \
  extern "C" GUEST_FUNC(name) {                     \
    SBX_ONLINE_SCREENS_FALLBACK(name)               \
    SessionRoomScreen* room = RoomAt(ctx.r3.u32);   \
    u32_be* started = At<u32_be>(ctx.r4.u32);       \
    (void)room;                                     \
    ctx.r3.u64 = (call) ? 1 : 0;                    \
  }
SBX_ROOM_STEP(sub_8226AE90, SessionRoomIntroSettings(g, room, started))
SBX_ROOM_STEP(sub_822684E8, SessionRoomShowRows(g, room, started))
SBX_ROOM_STEP(sub_8226B1B8, SessionRoomMenuRowChange(g, room, started))
SBX_ROOM_STEP(sub_8226A0E8, SessionRoomEditSetting(g, room, started, ctx.r5.s32))
SBX_ROOM_STEP(sub_822685B8, SessionRoomShowHostRows(g, room, started))
SBX_ROOM_STEP(sub_8226B2F8, SessionRoomHostRowChange(g, room, started))
SBX_ROOM_STEP(sub_82269FA0, SessionRoomEditHostSetting(g, room, started, ctx.r5.s32))
SBX_ROOM_STEP(sub_8226B480, SessionRoomIntroSessions(g, room, started))
SBX_ROOM_STEP(sub_822686B8, SessionRoomShowSessionRows(g, started))
SBX_ROOM_STEP(sub_82268790, SessionRoomBackToMenu(g, room, started))
SBX_ROOM_STEP(sub_8226B638, SessionRoomSessionRowChange(g, room, started))
SBX_ROOM_STEP(sub_82268858, SessionRoomToRoom(g, room, started, true))
SBX_ROOM_STEP(sub_822688E0, SessionRoomIntroRoom(g, room, started, true))
SBX_ROOM_STEP(sub_82268A28, SessionRoomToRoom(g, room, started, false))
SBX_ROOM_STEP(sub_82268AB0, SessionRoomIntroRoom(g, room, started, false))
SBX_ROOM_STEP(sub_82268BF8, SessionRoomShowHostTabs(g, room, started))
SBX_ROOM_STEP(sub_8226B800, SessionRoomHostTabChange(g, room, started))
SBX_ROOM_STEP(sub_82268DD8, SessionRoomGrayTabs(g, started))
SBX_ROOM_STEP(sub_82268F28, SessionRoomLightTabs(g, started))
SBX_ROOM_STEP(sub_8226B9F8, SessionRoomLightFirstTab(g, room, started))
SBX_ROOM_STEP(sub_8226BB10, SessionRoomGrayFirstTab(g, room, started))
SBX_ROOM_STEP(sub_8226D5D0, SessionRoomGuestJoined(g, room, started))
SBX_ROOM_STEP(sub_8226D6B8, SessionRoomGuestLeft(g, room, started))
SBX_ROOM_STEP(sub_8226BC58, SessionRoomIntroHostSettings(g, room, started))
SBX_ROOM_STEP(sub_8226BEF0, SessionRoomToHostSettings(g, room, started))
SBX_ROOM_STEP(sub_8226C0C0, SessionRoomToRoomFromSettings(g, room, started))
SBX_ROOM_STEP(sub_82269088, SessionRoomFadeOut(g, started))
#undef SBX_ROOM_STEP

// The panels: r3 the room (most unread), then their arguments.
extern "C" GUEST_FUNC(sub_82269538) {  // ShowHostCard: r4 local, r5 shown
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269538)
  SessionRoomShowHostCard(g, ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8226C500) {  // ShowGuestCard: r4 local, r5 shown
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226C500)
  SessionRoomShowGuestCard(g, ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82269438) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269438)
  SessionRoomShowRules(g);
}

extern "C" GUEST_FUNC(sub_82269138) {  // r4 the first session shown
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269138)
  SessionRoomShowSessions(g, RoomAt(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82269248) {  // r4 the session
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269248)
  SessionRoomShowSession(g, RoomAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82269938) {  // r4 the row, r5 the value, r6 the one before
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269938)
  SessionRoomShowPrivateSetting(g, RoomAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_82269AB8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269AB8)
  SessionRoomShowHostSetting(g, RoomAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_82269C08) {  // r4 the row
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269C08)
  SessionRoomHostHelp(g, RoomAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82269D20) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269D20)
  SessionRoomGuestHelp(g, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82269DE8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269DE8)
  SessionRoomMenuHelp(g, RoomAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82269EA0) {  // r5 editing the last row
  SBX_ONLINE_SCREENS_FALLBACK(sub_82269EA0)
  SessionRoomSettingsHelp(g, RoomAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8226E278) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226E278)
  SessionRoomSetUpHostRoom(g, RoomAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8226E3F8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8226E3F8)
  SessionRoomSetUpGuestRoom(g, RoomAt(ctx.r3.u32));
}

// The messages to the other console (r3 the room, unread).
#define SBX_ROOM_SEND(name, call)       \
  extern "C" GUEST_FUNC(name) {         \
    SBX_ONLINE_SCREENS_FALLBACK(name)   \
    call(g);                            \
  }
SBX_ROOM_SEND(sub_8226E578, SessionRoomSendCarPartA)
SBX_ROOM_SEND(sub_8226E778, SessionRoomSendCarPartB)
SBX_ROOM_SEND(sub_8226E920, SessionRoomSendCarPartC)
SBX_ROOM_SEND(sub_8226EAF0, SessionRoomSendCourse)
SBX_ROOM_SEND(sub_8226EBD8, SessionRoomSendRules)
SBX_ROOM_SEND(sub_8226EC90, SessionRoomSendStatus)
#undef SBX_ROOM_SEND
