// The online results after a match (Type12Screen9, UI movie 43): the wins of
// both players, the points, the profile names, and the menu (rematch, the
// peer's profile card, leave).

#include "game/menu.h"
#include "game/menu_sounds.h"
#include "game/network.h"
#include "game/online_screens.h"

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/race_screens.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/sound_layer.h"
#include "game/system_library.h"
#include "game/tuning_pages.h"
#include "game/type12_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/online_mode.h"
#include "game/xapi.h"
#include "hooks/custom_music.h"
#include "online/sockets.h"
#include "renderer/buffers.h"

#include <cstring>
#include <iterator>


namespace game::online {

using guest::At;
using guest::Guest;

uint32_t RunUiMovie(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}
void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}
void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}
void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, node, entry);  // UiMovie::SetNodeTexture
}
void SetText(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string) {
  UiMovieSetText(g, movie, scene, node, string);
}
void SetTextWith(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string,
                 uint32_t argument) {
  UiMovieSetText(g, movie, scene, node, string, argument);
}
void SetCharText(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t text) {
  UiMovieSetCharText(g, movie, scene, node, text);
}
// UiNode::SetRgb (sub_821E6160)
void SetNodeRgb(MovieNode* node, int32_t red, int32_t green, int32_t blue) {
  node->red = red;
  node->green = green;
  node->blue = blue;
}
// PlayNamed and loop it.
void PlayLooping(Guest& g, UiMovie* movie, int32_t named) {
  game::PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}

bool Fired(Guest& g, uint32_t action) {
  constexpr uint32_t kFiredSlot = 12;  // The action mapper's: pressed, or repeating while held.
  ActionMapperEntry* entry = guest::Element<ActionMapperEntry>(kMapperEntries, *At<u32_be>(kPlayerEntryIndex));
  return entry->disabled != 1 && (g.CallVirtual(entry->mapper.get(), kFiredSlot, action) & 0xFF) != 0;
}

bool FadeOutStep(Guest& g, u32_be* started, uint32_t movie, int32_t passes) {
  UiMovie* shown = FindMovie(movie);
  if (*started == 0) {
    ScreenFadesFadeOut(passes, 0, 0, 0, 0);
    *started = 1;
  }
  online::RunUiMovie(g, shown);
  return FadesDone();
}

void WaitForMovie(FrontEndScreen* screen, uint32_t movie) {
  screen->movie_loaded = UiMoviesIsLoaded(movie) ? 1 : 0;
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? 9 : 4;
  }
}

void LeaveScreen(Guest& g, FrontEndScreen* screen, uint32_t movie, MessageDispatcher* dispatcher,
                 uint32_t message) {
  if (UiMovie* shown = FindMovie(movie)) {
    UiMovieFinishAll(g, shown);
  }
  UiMoviesDelete(g, movie);
  screen->movie_loaded = 0;
  screen->machine.state = 7;
  QueueMessage(dispatcher, message);
}

}  // namespace game::online

namespace game {
namespace {

using namespace online;

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

constexpr uint32_t kMovie = kOnlineResultsMovie;

ScreenPages* Pages() { return At<ScreenPages>(Global(kOnlineResultsPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(kOnlineResultsCursor)); }

// .rdata: the fades' passes (5 in, 15 out) and the stats' y positions.
constexpr int32_t kFadeInPasses = 5;    // 0x82001BE4
constexpr int32_t kFadeOutPasses = 15;  // 0x82001BE8
constexpr float kRankedStatsY = 256.0f;   // 0x82001F84
constexpr float kPrivateStatsY = 216.0f;  // 0x820085EC
constexpr float kFirstRowY = 0.0f;        // 0x82000A24
constexpr float kLastRowY = 80.0f;        // 0x82001E64
constexpr float kRowHeight = 40.0f;
constexpr double kHelpScrollSpeed = 1.0;  // 0x82000A20


// Words other type 12 screens read.
constexpr uint32_t kRematchAsked = 0x8280F164;   // Set when the screen closes for a rematch.
constexpr uint32_t kSessionDialog = 0x8280F1B8;  // The dialog the session screen opens (6).
constexpr uint32_t kLeaveDialog = 0x8280F1AC;    // The leave dialog's kind (5 ranked host, 6).
constexpr uint32_t kLobbyStep = 0x8280F1E4;      // The lobby's step (2 after a match).
constexpr uint32_t kRankedShown = 0x8280F118;    // The lobby shows its ranked menu (one row fewer).
constexpr uint32_t kLastAverage = 0x8280F12C;    // The average kept from the last match.
constexpr uint32_t kGarageStage = 0x8280F188;    // The stand: +832 the car shown.
constexpr uint32_t kGarageStageCar = 832;

// What the results reported to the online layer.
constexpr uint32_t kMatchOutcome = 0x826B5E8C;  // +0 won, +4 lost
constexpr uint32_t kMatchPoints = 0x826B60FC;   // +0 the points, +4 -1 once sent
constexpr uint32_t kOutcomeByte = 0x826B65DE;
constexpr uint32_t kResultsReadByte = 0x826B65D8;
constexpr uint32_t kResultsReadWord = 0x826B65B4;
constexpr uint32_t kOutcomeWordA = 0x826B65B8;
constexpr uint32_t kOutcomeWordB = 0x826B6578;

// The race data's entries: the races of the match (their count at
// unknown_381792), each race's winning side at its +3924 (1 the host, 2 the
// joiner). The two players' cars are its first two racer records (1,880
// bytes copied).
RaceData* Races() { return At<RaceData>(Global(kRaceDataPointer)); }
constexpr uint32_t kCarBytes = 1880;

// The profile name of the user picking (Xbox Live: XUserGetName's copy).
constexpr uint32_t kProfileNameBytes = 256;
// The user the peer's profile card is shown to.
constexpr uint32_t kProfileCardUser = 0x82608AE4;
// The game's lobby wait words: -1 none, on the host and the joiner.
constexpr uint32_t kHostWait = 0x82608AC0;
constexpr uint32_t kJoinerWait = 0x82608ABC;

// The highest total shown.
constexpr uint32_t kMaxTotal = 9999999;

// Messages.
constexpr uint32_t kMessageClose = 4;
constexpr uint32_t kMessageRematch = 12;
constexpr uint32_t kMessageBack = 13;
constexpr uint32_t kMessagePointsSent = 16;
constexpr uint32_t kMessageSessionDialog = 18;
constexpr uint32_t kMessageLeaveDialog = 19;
constexpr uint32_t kMessageResultsShown = 29;
constexpr uint32_t kMessageStatusOut = 37;
constexpr uint32_t kMessageStatusOut2 = 40;

// Machine states.
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateDormant = 9;
constexpr uint32_t kStateLeaveA = 14;
constexpr uint32_t kStateLeaveB = 15;

// The pages.
constexpr int32_t kPageMenu = 0;
constexpr int32_t kPageSessionEnded = 1;
constexpr int32_t kPageClosed = 2;
constexpr int32_t kPageWaitSend = 5;
constexpr int32_t kPageSent = 6;
// The transitions (Draw's table).
constexpr int32_t kStepIntro = 0;
constexpr int32_t kStepRowChange = 3;
constexpr int32_t kStepLeave = 4;
constexpr int32_t kStepClose = 5;
constexpr int32_t kStepBack = 2;

// The menu's rows.
constexpr int32_t kRowRematch = 0;
constexpr int32_t kRowPlayerReview = 1;
constexpr int32_t kRowLeave = 2;
constexpr int32_t kLastRow = 2;

constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kMusicKind = 2;  // The music's bank slot.

// The menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;
constexpr uint32_t kSoundBuzzer = 3;
constexpr uint32_t kSoundMove = 4;

uint32_t NetState() { return Global(OnlineWords::kNetState); }
bool Ranked() { return Global(OnlineWords::kRanked) != 0; }

void MoveCursorTo(MenuCursor* cursor, int32_t row) {
  const int32_t was = cursor->row;
  cursor->row = row;
  cursor->previous_row = was;
}

// The music (sound kind 2) faded out and stopped, and the jingle played;
// the frame is the caller's original frame, its words at the original's
// offsets.
void StopMusicForJingle(Guest& g, StackFrame& frame, uint32_t kind_at, uint32_t zero_at,
                        uint32_t stop_at, uint32_t bank_at, uint32_t cue_at, uint32_t cue) {
  void* manager = At<void>(Global(kSoundManager));
  *At<u32_be>(frame.Local(zero_at)) = 0;
  *At<u32_be>(frame.Local(kind_at)) = kMusicKind;
  g.CallVirtual(manager, AudioManagerSlots::kStopCue, frame.Local(kind_at),
                frame.Local(zero_at));
  *At<u32_be>(frame.Local(stop_at)) = kMusicKind;
  g.CallVirtual(At<void>(Global(kSoundManager)), AudioManagerSlots::kReleaseBank,
                frame.Local(stop_at));
  *At<u32_be>(frame.Local(cue_at)) = cue;
  *At<u32_be>(frame.Local(bank_at)) = 1;
  PlaySoundCue(g, At<guest::u32_be>(frame.Local(bank_at)),
               At<guest::u32_be>(frame.Local(cue_at)));  // Sound::Play
}

// The peer to send to: the first in the host's list (none when it's
// empty), or the joiner's one peer.
bool PeerAddress(uint32_t* peer) {
  if (Global(OnlineWords::kLink + 4) == 1) {
    const uint32_t first = Global(OnlineWords::kPeers + 4);
    const uint32_t end = Global(OnlineWords::kPeers + 8);
    if (first == end) {
      return false;
    }
    *peer = Global(first + 8);
    return true;
  }
  *peer = Global(OnlineWords::kJoinerPeer + 8);
  return true;
}

// The other player's identity (sub_8225E0D0, 32 bytes) into `buffer` on
// the caller's frame; returns where it is.
uint32_t PeerIdentity(Guest& g, uint32_t buffer) {
  OnlineSessionGet(At<uint8_t>(buffer));
  return buffer;
}

// ---- The help line and dialogs

// OnlineResults::SetHelp (sub_82261188): the row's help text, scrolling.
void SetHelp(Guest& g, OnlineResultsScreen* screen) {
  constexpr int32_t kHelpScene = 2;
  constexpr uint32_t kRematchHelp = 972;
  constexpr uint32_t kPlayerReviewHelp = 973;
  constexpr uint32_t kLeaveHelp = 974;
  constexpr uint32_t kNoRematchText = 0x820114C0;  // .rdata, 8-bit
  constexpr uint32_t kScrollDelay = 300;
  UiMovie* movie = FindMovie(kMovie);
  const int32_t row = Cursor()->row;
  if (row == kRowRematch) {
    if (screen->connected == 1) {
      SetText(g, movie, kHelpScene, 0, kRematchHelp);
    } else {
      SetCharText(g, movie, kHelpScene, 0, kNoRematchText);
    }
  } else if (row == kRowPlayerReview) {
    SetText(g, movie, kHelpScene, 0, kPlayerReviewHelp);
  } else if (row == kRowLeave) {
    SetText(g, movie, kHelpScene, 0, kLeaveHelp);
  }
  UiMovieRestartTextScroll(g, movie, kHelpScene, 0);
  UiMovieSetTextScroll(g, movie, kHelpScene, 0, kScrollDelay,
                       float(kHelpScrollSpeed));  // UiMovie::SetTextScrollTiming
  UiMovieScrollText(g, movie, kHelpScene, 0, 1u);            // UiMovie::SetTextScroll
}

// The dialog on scene 1: its frame shown, the parts and buttons by kind.
void ShowDialogFrame(Guest& g, UiMovie* movie, bool title_shown) {
  constexpr int32_t kScene = 1;
  ShowNode(g, movie, kScene, 0);
  if (title_shown) {
    ShowNode(g, movie, kScene, 1);
  } else {
    HideNode(g, movie, kScene, 1);
  }
  HideNode(g, movie, kScene, 2);
  HideNode(g, movie, kScene, 10);
  SetNodeTexture(g, movie, kScene, 4, 0);
  SetNodeTexture(g, movie, kScene, 5, 0);
}

// OnlineResults::ShowSessionEnded (sub_82261280): the plain dialog.
void ShowSessionEndedDialog(Guest& g) { ShowDialogFrame(g, FindMovie(kMovie), false); }

// OnlineResults::ShowQuestion (sub_82261328): the dialog with its title and
// the yes/no buttons (textures 2 and 8).
void ShowQuestionDialog(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  ShowDialogFrame(g, movie, true);
  SetNodeTexture(g, movie, 1, 6, 2);
  SetNodeTexture(g, movie, 1, 7, 8);
}

// OnlineResults::ShowLeaveQuestion (sub_822613F8): the same with buttons 1.
void ShowLeaveDialog(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  ShowDialogFrame(g, movie, true);
  SetNodeTexture(g, movie, 1, 6, 1);
  SetNodeTexture(g, movie, 1, 7, 1);
}

// ---- Draw's transitions

// The wins' frame on node 25 and the win/loss/draw animations: 0 won, 1 lost,
// 3 even (or a loss that counts as none).
int32_t OutcomeFrame(const OnlineResultsScreen* screen) {
  const int32_t wins = int32_t(screen->wins), losses = int32_t(screen->losses);
  if (losses < wins) {
    return 0;
  }
  if (losses > wins && screen->unknown_9676 == 0) {
    return 1;
  }
  return 3;
}

// The rows' marker on scene 3 node 0.
void PlaceRowMarker(UiMovie* movie, int32_t row) {
  UiMovieFindNode(movie, 3, 0)->y = float(row * int32_t(kRowHeight));
}

// OnlineResults::Intro (sub_82261780): the results set up and the intro
// played; done once its run and the fades have ended.
bool Intro(Guest& g, OnlineResultsScreen* screen, u32_be* started) {
  constexpr uint32_t kFrame = 512;
  constexpr uint32_t kNameAt = 160;
  constexpr uint32_t kIdentityAt = 128;
  constexpr uint32_t kIdentityCopyAt = 96;
  StackFrame frame(g.ctx, kFrame);
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    UiMovieFindNode(movie, -1, 3)->y = Ranked() ? kRankedStatsY : kPrivateStatsY;
    SetNodeTexture(g, movie, -1, 25, uint32_t(OutcomeFrame(screen)));
    for (int32_t i = 0; i < 3; i++) {
      const int32_t mine = 40 + i, theirs = 43 + i;
      if (Global(OnlineWords::kPlayerCount) > uint32_t(i)) {
        uint32_t lit = 0;
        if (int32_t(screen->wins) > i) {
          ShowNode(g, movie, mine, 0);
          lit = 1;
        } else {
          HideNode(g, movie, mine, 0);
        }
        SetNodeTexture(g, movie, mine, 1, lit);
        lit = 0;
        if (int32_t(screen->losses) > i) {
          ShowNode(g, movie, theirs, 0);
          lit = 1;
        } else {
          HideNode(g, movie, theirs, 0);
        }
        SetNodeTexture(g, movie, theirs, 1, lit);
        ShowNode(g, movie, -1, mine);
        ShowNode(g, movie, -1, theirs);
      } else {
        HideNode(g, movie, -1, mine);
        HideNode(g, movie, -1, theirs);
      }
    }
    SetText(g, movie, 3, 5, 312);
    SetText(g, movie, 3, 6, 315);
    SetText(g, movie, 3, 7, 115);
    SetNodeTexture(g, movie, -1, 8, Ranked() ? 1u : 0u);
    SetHelp(g, screen);
    // The profile name made 8-bit (WideCharToMultiByte).
    const uint32_t name = OnlineWords::kUsers + 14 + slot * 32;
    game::xapi::WideCharToMultiByte(g, 0u, name, -1, frame.Local(kNameAt), kProfileNameBytes, nullptr);
    SetCharText(g, movie, -1, 32, frame.Local(kNameAt));
    const uint32_t identity = PeerIdentity(g, frame.Local(kIdentityAt));
    std::memcpy(At<uint8_t>(frame.Local(kIdentityCopyAt)), At<uint8_t>(identity), 32);
    SetCharText(g, movie, -1, 36, frame.Local(kIdentityCopyAt));
    if (!Ranked()) {
      constexpr uint32_t kNumber = 8;  // "%d"
      SetText(g, movie, -1, 26, 324);
      SetText(g, movie, -1, 27, 317);
      SetText(g, movie, -1, 28, 318);
      SetTextWith(g, movie, -1, 29, kNumber, screen->points);
      const uint32_t total = screen->total_points;
      SetTextWith(g, movie, -1, 30, kNumber, total > kMaxTotal ? kMaxTotal : total);
      SetTextWith(g, movie, -1, 31, kNumber, screen->average_points);
      ShowNode(g, movie, -1, 11);
    } else {
      HideNode(g, movie, -1, 11);
    }
    PlaceRowMarker(movie, Cursor()->row);
    PlayLooping(g, movie, 66);
    PlayLooping(g, movie, 0);
    PlayNamed(g, movie, 65);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    screen->movie_idle = 0;
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    screen->movie_idle = 1;
  }
  if (!FadesDone()) {
    return false;
  }
  return screen->movie_idle != 0;
}

// OnlineResults::ShowResults (sub_82260E50): the outcome and the wins'
// lights played.
bool ShowResults(Guest& g, OnlineResultsScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    PlayLooping(g, movie, 45);
    const int32_t row = Cursor()->row;
    if (row == kRowRematch && screen->connected != 1) {
      SetNodeRgb(UiMovieFindNode(movie, 3, 5), 179, 179, 179);
    } else {
      PlayLooping(g, movie, row + 7);
    }
    const int32_t outcome = OutcomeFrame(screen);
    PlayLooping(g, movie, outcome == 0 ? 61 : outcome == 1 ? 62 : 64);
    for (int32_t i = 0; i < 3; i++) {
      const int32_t lights = 50 + 2 * i;
      if (Global(OnlineWords::kPlayerCount) > uint32_t(i)) {
        if (int32_t(screen->wins) > i) {
          PlayLooping(g, movie, lights);
        } else {
          PlayNamed(g, movie, lights - 1);
        }
        if (int32_t(screen->losses) > i) {
          PlayLooping(g, movie, lights + 6);
        } else {
          PlayNamed(g, movie, lights + 5);
        }
        ShowNode(g, movie, -1, 40 + i);
        ShowNode(g, movie, -1, 43 + i);
      } else {
        HideNode(g, movie, -1, 40 + i);
        HideNode(g, movie, -1, 43 + i);
      }
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// OnlineResults::BackToMenu (sub_82261C18): the row highlighted again.
bool BackToMenu(Guest& g, OnlineResultsScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    MenuCursor* cursor = Cursor();
    UiMovieFinishNamed(g, movie, cursor->previous_row + 7);
    UiMovieFinishNamed(g, movie, 17);
    UiMovieFinishNamed(g, movie, 18);
    SetHelp(g, screen);
    PlaceRowMarker(movie, Cursor()->row);
    PlayLooping(g, movie, Cursor()->row + 7);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// The rematch row grayed out (animations 31 and 32 run to their ends).
void GrayRematchRow(Guest& g, UiMovie* movie) {
  PlayNamed(g, movie, 31);
  UiMovieFinishNamed(g, movie, 31);
  PlayNamed(g, movie, 32, 1, 1);
  UiMovieFinishNamed(g, movie, 32);
}

// OnlineResults::MoveRow (sub_82261D20): the highlight moved to the row;
// the arrows' animation, or the marker jumped across the wrap.
bool MoveRow(Guest& g, OnlineResultsScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 17);
    UiMovieFinishNamed(g, movie, 18);
    MenuCursor* cursor = Cursor();
    const int32_t previous = cursor->previous_row;
    if (previous != 0 || screen->connected == 1) {
      UiMovieFinishNamed(g, movie, previous + 7);
    }
    const int32_t row = Cursor()->row;
    if (row == kRowRematch && screen->connected != 1) {
      GrayRematchRow(g, movie);
    } else {
      PlayLooping(g, movie, row + 7);
    }
    cursor = Cursor();
    if (cursor->moved == -1) {
      if (cursor->previous_row == 2 && cursor->row == 0) {
        UiMovieFindNode(movie, 3, 0)->y = kFirstRowY;
      } else {
        PlayNamed(g, movie, 17);
      }
    } else if (cursor->moved == 1) {
      if (cursor->previous_row == 0 && cursor->row == 2) {
        UiMovieFindNode(movie, 3, 0)->y = kLastRowY;
      } else {
        PlayNamed(g, movie, 18);
      }
    }
    SetHelp(g, screen);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// OnlineResults::LeaveRow (sub_82261F10): the rematch row grayed when it was
// the one picked; the stats' text grayed.
bool LeaveRow(Guest& g, OnlineResultsScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    if (Cursor()->row == kRowRematch) {
      UiMovieFinishNamed(g, movie, 7);
      GrayRematchRow(g, movie);
      SetHelp(g, screen);
    }
    SetNodeRgb(UiMovieFindNode(movie, 3, 5), 179, 179, 179);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// OnlineResults::Close (sub_822610D8): the fade out; done once the fades are.
bool Close(Guest& g, u32_be* started) {
  return FadeOutStep(g, started, kMovie, kFadeOutPasses);
}

// ---- The pages' ticks

// The lobby status (message 23: this player's status word) to the peer.
void SendLobbyStatus(Guest& g, StackFrame& frame) {
  constexpr uint32_t kRecordAt = 176;
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  uint8_t* record = At<uint8_t>(frame.Local(kRecordAt));
  // Its first two bytes are the frame's.
  record[2] = OnlineMessage::kLobbyStatus;
  record[3] = uint8_t(Global(OnlineWords::kUserStatus + slot * 4));
  uint32_t peer = 0;
  if (PeerAddress(&peer)) {
    network::SendReliable(g, At<NetMessage>(frame.Local(kRecordAt)), peer);  // Network::Send
  }
}

// OnlineResults::MenuTick (sub_82262B00): the session's end, the lobby status
// each second, and the menu's rows.
void MenuTick(Guest& g, OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kFrame = 1552;
  StackFrame frame(g.ctx, kFrame);
  if (Global(OnlineWords::kLink + 88) != 0) {
    const uint32_t state = NetState();
    if (state == OnlineWords::kRace || state == OnlineWords::kLobbyAfterRace) {
      SystemLinkEndSession(g);                          // Session::Leave
      sbx::online::NetStateSet(g, OnlineWords::kOffline);  // NetState::Set
      screen->connected = 0;
      if (Global(OnlineWords::kRanked) == 1) {
        ShowPage(Pages(), kPageSessionEnded);
      }
      return;
    }
  }
  if (screen->status_ticks == 0 && screen->connected == 1) {
    const uint32_t host = Global(OnlineWords::kLink + 4);
    if ((int32_t(Global(kHostWait)) != -1 && host == 1) ||
        (int32_t(Global(kJoinerWait)) != -1 && host == 0)) {
      SendLobbyStatus(g, frame);
    }
  }
  screen->status_ticks = (screen->status_ticks + 1) % 30;
  MenuStepList(g, Cursor());
  MenuCursor* cursor = Cursor();
  // A private session has no rematch row to land on: the move goes past it.
  if (!Ranked() && cursor->row == kRowRematch) {
    if (cursor->previous_row == kRowLeave) {
      cursor->row = kRowPlayerReview;
      cursor->previous_row = kRowLeave;
      cursor->moved = -1;
    } else {
      cursor->row = kRowLeave;
      cursor->previous_row = kRowPlayerReview;
      cursor->moved = 1;
    }
    cursor = Cursor();
  }
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    const int32_t row = Cursor()->row;
    if (uint32_t(row) > uint32_t(kRowLeave)) {
      // No row.
    } else if (row == kRowRematch) {
      uint32_t sound = kSoundBuzzer;
      if (screen->connected == 1) {
        StopMusicForJingle(g, frame, 88, 92, 96, 84, 80, 3);
        screen->rematch = 0;
        StartTransition(Pages(), kStepClose, kNoPage, kPageClosed);
        sound = kSoundAccept;
      }
      PlayMenuSound(g, sound);
    } else if (row == kRowPlayerReview) {
      const uint32_t identity = PeerIdentity(g, frame.Local(144));
      // Xbox Live: XShowPlayerReviewUI
      system_library::ShowPlayerReview(uint32_t(Global(kPlayerEntryIndex)),
                                       uint64_t(*At<guest::be<uint64_t>>(identity + 16)));
      PlayMenuSound(g, kSoundAccept);
    } else {
      const bool ranked_host = Global(OnlineWords::kLink + 4) == 1 && Global(OnlineWords::kRanked) == 1;
      Global(kLeaveDialog) = ranked_host ? 5 : 6;
      QueueMessage(dispatcher, kMessageLeaveDialog);
      ShowLeaveDialog(g);
      screen->pages_active = 0;
      PlayMenuSound(g, kSoundAccept);
    }
  } else if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, kSoundCancel);
    if (Cursor()->row != kRowLeave) {
      StartTransition(Pages(), kStepBack, kNoPage, kPageMenu);
      MoveCursorTo(Cursor(), kRowLeave);
    }
  } else if (MenuCursorPressed(g, Cursor(), 160)) {
    const uint32_t identity = PeerIdentity(g, frame.Local(144));
    // Xbox Live: XShowGamerCardUI
    system_library::ShowProfileCard(uint32_t(Global(kProfileCardUser)),
                                    uint64_t(*At<guest::be<uint64_t>>(identity + 16)));
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(), kStepRowChange, kNoPage, kPageMenu);
  }
}

// OnlineResults::SessionEndedTick (sub_822616E0): a ranked session's end
// opens the session dialog.
void SessionEndedTick(Guest& g, OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  if (Global(OnlineWords::kRanked) != 1) {
    return;
  }
  Global(kSessionDialog) = 6;
  QueueMessage(dispatcher, kMessageSessionDialog);
  ShowSessionEndedDialog(g);
  screen->pages_active = 0;
}

// OnlineResults::WaitSendTick (sub_82262FC8): once the points are sent (or
// the peer has gone), the status messages go out and the page moves on.
void WaitSendTick(Guest& g, MessageDispatcher* dispatcher) {
  int32_t sent;
  bool peer_gone = Global(OnlineWords::kLink + 88) != 0;
  if (!peer_gone) {
    const uint32_t first = Global(OnlineWords::kPeers + 4);
    const uint32_t end = Global(OnlineWords::kPeers + 8);
    peer_gone = first == end && Global(OnlineWords::kLink + 4) == 1;
  }
  if (peer_gone) {
    Global(kMatchPoints + 4) = 0;
    sent = 0;
  } else {
    sent = int32_t(Global(kMatchPoints + 4));
  }
  if (sent == -1 || network::WriteAllStats(g) != 0) {  // Network::Busy
    return;
  }
  sbx::online::NetStateSet(g, 4106u);  // NetState::Set
  ShowPage(Pages(), kPageSent);
  QueueMessage(dispatcher, kMessageStatusOut);
  QueueMessage(dispatcher, kMessageStatusOut2);
}

}  // namespace

// ---- The machine's handlers

// OnlineResults::Create (sub_82260A08): the pages and the menu's cursor.
void OnlineResultsCreate(Guest& g, OnlineResultsScreen* screen) {
  screen->base.movie_loaded = 0;
  Global(kOnlineResultsPages) = AllocPages(g, sizeof(ScreenPages));
  Global(kOnlineResultsCursor) = AllocPages(g, sizeof(MenuCursor));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  MenuCursor* cursor = Cursor();
  ResetCursor(cursor, 0);
  screen->pages_active = 1;
  screen->accept_open = 1;
  screen->rematch = 0;
  screen->points = 0;
  screen->total_points = 0;
  screen->average_points = 0;
  screen->races = 0;
  screen->wins = 0;
  screen->losses = 0;
  screen->unknown_9676 = 0;
  screen->base.unknown_9624 = 0;
  screen->base.unknown_9628 = 0;
  screen->base.unknown_9632 = 0;
  screen->connected = 1;
  screen->music_started = 0;
  screen->movie_idle = 1;
  screen->status_ticks = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? kStateOpen : kStateDormant;
}

// OnlineResults::Destroy (sub_82260B80): the next state by the leave
// requests, the blocks freed.
void OnlineResultsDestroy(Guest& g, OnlineResultsScreen* screen) {
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = kStateLeaveA;
  } else if (screen->base.unknown_9632 == 1) {
    screen->base.machine.state = kStateLeaveB;
  }
  FreePages(g, Global(kOnlineResultsPages));
  FreePages(g, Global(kOnlineResultsCursor));
  Global(kOnlineResultsPages) = 0;
  Global(kOnlineResultsCursor) = 0;
}

// OnlineResults::WaitForMovie (sub_82260C10)
void OnlineResultsWaitForMovie(OnlineResultsScreen* screen) {
  online::WaitForMovie(&screen->base, kMovie);
}

// OnlineResults::Open (sub_82260C88, the dormant state's message 15): to the
// menu page at once when the movie is in, else to loading it.
void OnlineResultsOpen(OnlineResultsScreen* screen) {
  if (screen->base.movie_loaded == 0) {
    screen->base.machine.state = kStateOpen;
    return;
  }
  ShowPage(Pages(), kPageMenu);
  screen->base.machine.state = kStateStart;
}

// OnlineResults::FinishMovie (sub_82260CD8, message 29)
void OnlineResultsFinishMovie(Guest& g) { UiMovieFinishAll(g, FindMovie(kMovie)); }

// OnlineResults::Closed (sub_82260D18, state 8's message 3): a rematch's
// message or back.
void OnlineResultsClosed(OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  uint32_t message = kMessageBack;
  if (screen->rematch == 1) {
    Global(kRematchAsked) = 1;
    message = kMessageRematch;
  }
  QueueMessage(dispatcher, message);
  screen->base.machine.state = kStateDormant;
}

// OnlineResults::Leave (sub_82260D90): the movie finished and deleted.
void OnlineResultsLeave(Guest& g, OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  online::LeaveScreen(g, &screen->base, kMovie, dispatcher, kMessageClose);
}

// OnlineResults::CloseForRematch (sub_822609C0, message 44)
void OnlineResultsCloseForRematch(OnlineResultsScreen* screen) {
  StartTransition(Pages(), kStepClose, kNoPage, kPageClosed);
  screen->rematch = 1;
  screen->pages_active = 1;
}

// OnlineResults::Answer (sub_822614C8, message 38): the dialog's yes.
void OnlineResultsAnswer(Guest& g, OnlineResultsScreen* screen) {
  constexpr uint32_t kFrame = 160;
  if (screen->base.unknown_9624 == 1 || screen->base.unknown_9632 == 1 ||
      screen->base.unknown_9628 == 1 || screen->base.unknown_9636 == 1) {
    return;
  }
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (screen->accept_open == 1 && page == kPageMenu) {
    // Leaving: the music stopped, the session left, the menu closed.
    StackFrame frame(g.ctx, kFrame);
    screen->rematch = 1;
    StopMusicForJingle(g, frame, 84, 80, 88, 96, 92, 1);
    const uint32_t state = NetState();
    if (state == OnlineWords::kRace || state == OnlineWords::kLobbyAfterRace) {
      SystemLinkEndSession(g);  // Session::Leave
    }
    sbx::online::NetStateSet(g, OnlineWords::kOffline);  // NetState::Set
    ShowPage(Pages(), kPageClosed);
  } else if (screen->accept_open == 1 ? page == kPageSessionEnded : page == kPageMenu) {
    if (page == kPageSessionEnded) {
      StartTransition(pages, kStepLeave, kNoPage, kPageMenu);
    }
    ShowQuestionDialog(g);
  } else if (page == kPageSent) {
    StartTransition(pages, kStepIntro, 1, kPageMenu);
    ResetCursor(Cursor(), kLastRow);
    ScreenFadesFadeOut(1, 0, 0, 0, 0);
    MoveCursorTo(Cursor(), kLastRow);
  }
  screen->pages_active = 1;
}

// OnlineResults::Start (sub_822624F0): the match's wins and points, the
// music, the points sent and the menu set up; the race car copied back.
void OnlineResultsStart(Guest& g, OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kFrame = 1664;
  constexpr uint32_t kMusicKindAt = 84;
  constexpr uint32_t kMusicFlagAt = 80;
  constexpr uint32_t kEarnedAt = 160;
  constexpr uint32_t kIdentityAt = 128;
  constexpr uint32_t kIdentityCopyAt = 96;
  constexpr uint32_t kIdentityTargetAt = 120;  // The copy's +24: the reward's target.
  constexpr uint32_t kPointsAt = 272;
  constexpr uint32_t kWinMusic = 0x820069E0;   // "bgm_tmp_14"
  constexpr uint32_t kLoseMusic = 0x82006A1C;  // "bgm_tmp_08"
  StackFrame frame(g.ctx, kFrame);
  const uint32_t player = Global(kPlayerEntryIndex);
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  screen->races = 0;
  screen->unknown_9676 = 0;
  screen->rematch = 0;
  screen->pages_active = 1;
  screen->accept_open = 1;
  screen->base.unknown_9624 = 0;
  screen->base.unknown_9628 = 0;
  screen->base.unknown_9632 = 0;
  screen->music_started = 0;
  screen->movie_idle = 1;
  screen->status_ticks = 0;
  screen->points = 0;
  screen->total_points = 0;
  screen->average_points = 0;
  screen->wins = 0;
  screen->losses = 0;
  screen->connected = 1;
  RaceEntries* results = &Races()->entries;
  *At<uint8_t>(kResultsReadByte) = 0;
  Global(kResultsReadWord) = 0;
  screen->races = results->unknown_381792;
  screen->unknown_9676 = results->unknown_381796;
  for (int32_t i = 0; i < int32_t(screen->races); i++) {
    const uint32_t side = RaceEntriesAt(results, i)->unknown_3924;
    const uint32_t host = Global(OnlineWords::kLink + 4);
    if ((side == 1 && host == 1) || (side == 2 && host == 0)) {
      screen->wins = screen->wins + 1;
    } else if ((side == 1 && host == 0) || (side == 2 && host == 1)) {
      screen->losses = screen->losses + 1;
    }
  }
  // The music: won, or lost or even.
  *At<uint8_t>(frame.Local(kMusicFlagAt)) = 0;
  *At<u32_be>(frame.Local(kMusicKindAt)) = kMusicKind;
  const bool won = int32_t(screen->losses) < int32_t(screen->wins);
  custom_music::LoadBgm(g, frame.Local(kMusicKindAt), won ? kWinMusic : kLoseMusic,
                        frame.Local(kMusicFlagAt), won ? 0x82262678 : 0x822626B0);  // Bgm::Load
  bool ranked = Global(OnlineWords::kRanked) != 0;
  if (won && !ranked) {
    u32_be* earned = At<u32_be>(frame.Local(kEarnedAt));
    if (AchievementsCheck(g, 2, earned)) {
      AchievementsWrite(g, earned);
    }
  }
  ranked = Global(OnlineWords::kRanked) != 0;
  MenuCursor* cursor = nullptr;
  if (!ranked) {
    SaveData* save = SaveDataOf(0);
    const uint32_t identity = PeerIdentity(g, frame.Local(kIdentityAt));
    std::memcpy(At<uint8_t>(frame.Local(kIdentityCopyAt)), At<uint8_t>(identity), 32);
    if (int32_t(screen->losses) >= int32_t(screen->wins) && screen->unknown_9676 != 0) {
      screen->points = 0;
      screen->total_points = Global(OnlineWords::kUserTotals + slot * 4);
      screen->average_points = Global(kLastAverage);
    } else {
      // OnlinePoints::Add: this match's points into the save's record.
      const uint32_t points =
          uint32_t(race_states::AddReward(At<race_states::RewardTally>(AddressOf(save->unknown_128904)), results,
                                          uint32_t(Global(OnlineWords::kLink + 4)) != 0,
                                          int32_t(*At<u32_be>(frame.Local(kIdentityTargetAt)))));
      screen->points = points;
      screen->total_points = Global(OnlineWords::kUserTotals + slot * 4) + points;
      const uint32_t races = Global(OnlineWords::kUserRaces + slot * 4) + 1;
      screen->average_points = races != 0 ? screen->total_points / races : 0;
    }
    if (((player < 32 ? 1u << player : 0u) & Global(OnlineWords::kPointsSenders)) != 0 &&
        (int32_t(screen->losses) < int32_t(screen->wins) || screen->unknown_9676 == 0)) {
      // The points to the peer (message 26, the number big-endian from its
      // fourth byte; its first two bytes are the frame's).
      if (Global(OnlineWords::kLink + 88) == 0) {
        uint8_t* record = At<uint8_t>(frame.Local(kPointsAt));
        const uint32_t points = screen->points;
        record[6] = uint8_t(points);
        record[3] = uint8_t(points >> 24);
        record[4] = uint8_t(points >> 16);
        record[5] = uint8_t(points >> 8);
        record[2] = OnlineMessage::kPoints;
        uint32_t peer = 0;
        if (PeerAddress(&peer)) {
          network::SendReliable(g, At<NetMessage>(frame.Local(kPointsAt)), peer);  // Network::Send
        }
      } else {
        Global(kMatchPoints + 4) = 0;
      }
      const uint32_t won_match = int32_t(screen->wins) > int32_t(screen->losses) ? 1 : 0;
      Global(kMatchOutcome) = won_match;
      Global(kMatchPoints) = screen->points;
      *At<uint8_t>(kOutcomeByte) = 0;
      Global(kMatchOutcome + 4) = won_match == 0 ? 1 : 0;
      Global(kOutcomeWordA) = 0;
      Global(kOutcomeWordB) = 0;
      Global(kLobbyStep) = 2;
      QueueMessage(dispatcher, kMessagePointsSent);
      ScreenFadesFadeIn(1, 0, 0, 0, 0);
      ShowPage(Pages(), kPageWaitSend);
    } else {
      const uint32_t state = NetState();
      if (state == OnlineWords::kRace || state == OnlineWords::kLobbyAfterRace) {
        SystemLinkEndSession(g);  // Session::Leave
      }
      StartTransition(Pages(), kStepIntro, 1, kPageMenu);
      cursor = Cursor();
      ResetCursor(cursor, kLastRow);
      MoveCursorTo(Cursor(), kLastRow);
    }
  } else {
    const uint32_t state = NetState();
    if (state == OnlineWords::kRace || state == OnlineWords::kLobbyAfterRace) {
      sbx::online::NetStateSet(g, OnlineWords::kRaceFinished);  // NetState::Set
    } else {
      screen->connected = 0;
    }
    StartTransition(Pages(), kStepIntro, 1, kPageMenu);
    ResetCursor(Cursor(), kLastRow);
  }
  // The player's car back on the stand from the race's.
  const uint32_t car = Global(kGarageStage) + kGarageStageCar;
  const uint32_t which = Global(OnlineWords::kLink + 4) == 0 ? 1 : 0;
  Global(kRankedShown) = Global(OnlineWords::kRanked) == 1 ? 1 : 0;
  RacerRecord* source = &Races()->racers.records[which];
  GarageCarReset(g, At<GarageCar>(car));  // GarageCar::Reset
  renderer::Memcpy(g, car, AddressOf(source), kCarBytes);  // memcpy
  ShowQuestionDialog(g);
}

// OnlineResults::Tick (sub_82263138, the run state's message 1): the music
// started once, then the page's tick.
void OnlineResultsTick(Guest& g, OnlineResultsScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kFrame = 128;
  if (screen->music_started == 0) {
    StackFrame frame(g.ctx, kFrame);
    *At<u32_be>(frame.Local(80)) = kMusicKind;
    const uint32_t playing = g.CallVirtual(At<void>(Global(kSoundManager)),
                                           AudioManagerSlots::kIsLoading, frame.Local(80));
    if ((playing & 0xFF) == 0) {
      *At<u32_be>(frame.Local(88)) = kMusicKind;
      *At<u32_be>(frame.Local(84)) = 0;
      PlaySoundCue(g, At<guest::u32_be>(frame.Local(88)),
                   At<guest::u32_be>(frame.Local(84)));  // Sound::Play
      screen->music_started = 1;
      return;
    }
  }
  if (screen->pages_active != 1) {
    return;
  }
  switch (uint32_t(Pages()->page)) {
    case kPageMenu:
      MenuTick(g, screen, dispatcher);
      break;
    case kPageSessionEnded:
      SessionEndedTick(g, screen, dispatcher);
      break;
    case kPageClosed:
      QueueMessage(dispatcher, kMessageResultsShown);
      break;
    case kPageWaitSend:
      WaitSendTick(g, dispatcher);
      break;
    case kPageSent:
      if (NetState() == OnlineWords::kLobbyAfterRace) {
        SystemLinkEndSession(g);  // Session::Leave
      }
      break;
    default:
      break;
  }
}

// OnlineResults::Draw (sub_82262398, the run state's message 0): the running
// transition to its end, else the movie run.
void OnlineResultsDraw(Guest& g, OnlineResultsScreen* screen) {
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (page == kPageWaitSend || page == kPageSent) {
    return;
  }
  UiMovie* movie = FindMovie(kMovie);
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (page != kPageClosed) {
      RunUiMovie(g, movie);
    }
    return;
  }
  u32_be* started = &pages->unknown_24;
  bool done = true;
  switch (uint32_t(transition)) {
    case 0:
      done = Intro(g, screen, started);
      break;
    case 1:
      done = ShowResults(g, screen, started);
      break;
    case 2:
      done = BackToMenu(g, screen, started);
      break;
    case 3:
      done = MoveRow(g, screen, started);
      break;
    case 4:
      done = LeaveRow(g, screen, started);
      break;
    case 5:
      done = Close(g, started);
      break;
    default:
      break;
  }
  if (done) {
    FinishTransition(Pages());
  }
}

// ---- The machines' set-ups (each InitStates: the common transitions for the
// screen's id (sub_822788D0), then its own, on the original's frame)

namespace {

// The run state's messages the screens answer.
constexpr uint32_t kStateRun = 5;
constexpr uint32_t kStateClosing = 8;

void InitOnlineScreen(Guest& g, FrontEndScreen* screen, uint32_t id, const Transition* transitions,
                      const FunctorSlots* slots, size_t count, uint32_t frame_bytes) {
  StackFrame frame(g.ctx, frame_bytes);
  AddType12CommonTransitions(g, &screen->machine, id,
                             AddressOf(screen));  // OnlineScreens::AddCommonTransitions
  AddTransitionsOnFrame(g, &screen->machine, AddressOf(screen), transitions, slots, count,
                        kCallerFrame);
}

constexpr uint32_t kInitFrame = 592;
constexpr Transition kSessionListTransitions[] = {
    {kStateRun, 28, 0x8225EC00, kStateClosing},  // SessionList::Close
    {kStateClosing, ScreenMessage::kWaitDone, 0x8225EC40, 0},  // SessionList::Closed
    {kStateDormant, 14, 0x8225EBB0, 0},  // SessionList::Open
    {kStateRun, 38, 0x8225F798, 0},      // SessionList::OnResults
    {kStateRun, 39, 0x8225E330, 0},
    {kStateRun, 40, 0x8225E340, 0},
    {kStateRun, 44, 0x8225E350, 0},
};
constexpr FunctorSlots kSessionListSlots[] = {{292, 324}, {260, 484}, {196, 420}, {132, 356},
                                              {164, 388}, {228, 452}, {100, 516}};

constexpr Transition kResultsTransitions[] = {
    {kStateRun, kMessageResultsShown, 0x82260CD8, kStateClosing},  // FinishMovie
    {kStateClosing, ScreenMessage::kWaitDone, 0x82260D18, 0},      // Closed
    {kStateDormant, 15, 0x82260C88, 0},                            // Open
    {kStateRun, 38, 0x822614C8, 0},                                // Answer
    {kStateRun, 39, 0x82263290, 0},                                // OpenAccept
    {kStateRun, 40, 0x822632A0, 0},                                // CloseAccept
    {kStateRun, 44, 0x822609C0, 0},                                // CloseForRematch
};
constexpr FunctorSlots kResultsSlots[] = {{292, 324}, {260, 484}, {196, 420}, {132, 356},
                                          {164, 388}, {228, 452}, {100, 516}};

constexpr uint32_t kLobbyInitFrame = 528;
constexpr Transition kLobbyTransitions[] = {
    {kStateRun, 26, 0x82263628, kStateClosing},               // Lobby::FinishMovie
    {kStateClosing, ScreenMessage::kWaitDone, 0x82263668, 0},  // Lobby::Closed
    {kStateDormant, 12, 0x822635D8, 0},                        // Lobby::Open
    {kStateRun, 38, 0x82265820, 0},                            // Lobby::Answer
    {kStateRun, 39, 0x82263290, 0},                            // OpenAccept
    {kStateRun, 40, 0x822632A0, 0},                            // CloseAccept
};
constexpr FunctorSlots kLobbySlots[] = {{260, 292}, {164, 356}, {228, 420},
                                        {132, 324}, {196, 388}, {100, 452}};

}  // namespace

// Type12Screen8::InitStates (sub_822603F0), Type12Screen9::InitStates
// (sub_82262010), Type12Screen6::InitStates (sub_82265D28).
void SessionListInitStates(Guest& g, FrontEndScreen* screen) {
  InitOnlineScreen(g, screen, 8, kSessionListTransitions, kSessionListSlots,
                   std::size(kSessionListTransitions), kInitFrame);
}
void OnlineResultsInitStates(Guest& g, FrontEndScreen* screen) {
  InitOnlineScreen(g, screen, 9, kResultsTransitions, kResultsSlots, std::size(kResultsTransitions),
                   kInitFrame);
}
void LobbyInitStates(Guest& g, FrontEndScreen* screen) {
  InitOnlineScreen(g, screen, 6, kLobbyTransitions, kLobbySlots, std::size(kLobbyTransitions),
                   kLobbyInitFrame);
}

// Messages 39 and 40 of the lobby and results screens (one body each in
// both machines): accept on their first page goes on, or not. The screens
// keep the word at +9644 (OnlineResultsScreen::accept_open,
// OnlineMenuScreen::accept_open).
void SetAcceptOpen(uint32_t screen, uint32_t open) {
  constexpr uint32_t kAcceptOpen = 9644;
  *At<u32_be>(screen + kAcceptOpen) = open;
}

}  // namespace game

using game::MessageDispatcher;
using game::OnlineResultsScreen;
using guest::At;

namespace {
OnlineResultsScreen* ScreenAt(uint32_t address) { return At<OnlineResultsScreen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
guest::u32_be* StartedAt(uint32_t address) { return At<guest::u32_be>(address); }
}  // namespace

// The screen's steps, for the recompiled callers with the flag off and the
// other recompiled code.
extern "C" GUEST_FUNC(sub_82261188) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261188)
  game::SetHelp(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82261280) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261280)
  game::ShowSessionEndedDialog(g);
}

extern "C" GUEST_FUNC(sub_82261328) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261328)
  game::ShowQuestionDialog(g);
}

extern "C" GUEST_FUNC(sub_822613F8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822613F8)
  game::ShowLeaveDialog(g);
}

extern "C" GUEST_FUNC(sub_82261780) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261780)
  ctx.r3.u64 = game::Intro(g, ScreenAt(ctx.r3.u32), StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82260E50) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260E50)
  ctx.r3.u64 = game::ShowResults(g, ScreenAt(ctx.r3.u32), StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82261C18) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261C18)
  ctx.r3.u64 = game::BackToMenu(g, ScreenAt(ctx.r3.u32), StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82261D20) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261D20)
  ctx.r3.u64 = game::MoveRow(g, ScreenAt(ctx.r3.u32), StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82261F10) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82261F10)
  ctx.r3.u64 = game::LeaveRow(g, ScreenAt(ctx.r3.u32), StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822610D8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822610D8)
  ctx.r3.u64 = game::Close(g, StartedAt(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82262B00) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82262B00)
  game::MenuTick(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822616E0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822616E0)
  game::SessionEndedTick(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82262FC8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82262FC8)
  game::WaitSendTick(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82260A08) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260A08)
  game::OnlineResultsCreate(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82260B80) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260B80)
  game::OnlineResultsDestroy(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822609B0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822609B0)
  game::UiMoviesOpen(g, game::kOnlineResultsMovie, game::kOnlineResultsAsset);
}

extern "C" GUEST_FUNC(sub_82260C10) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260C10)
  game::OnlineResultsWaitForMovie(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82260C88) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260C88)
  game::OnlineResultsOpen(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82260CD8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260CD8)
  game::OnlineResultsFinishMovie(g);
}

extern "C" GUEST_FUNC(sub_82260D18) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260D18)
  game::OnlineResultsClosed(ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82260D90) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260D90)
  game::OnlineResultsLeave(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822609C0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822609C0)
  game::OnlineResultsCloseForRematch(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822614C8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822614C8)
  game::OnlineResultsAnswer(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822624F0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822624F0)
  game::OnlineResultsStart(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82263138) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263138)
  game::OnlineResultsTick(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82262398) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82262398)
  game::OnlineResultsDraw(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822603F0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822603F0)
  game::SessionListInitStates(g, At<game::FrontEndScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82262010) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82262010)
  game::OnlineResultsInitStates(g, At<game::FrontEndScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82265D28) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265D28)
  game::LobbyInitStates(g, At<game::FrontEndScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82263290) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263290)
  game::SetAcceptOpen(ctx.r3.u32, 1);
}

extern "C" GUEST_FUNC(sub_822632A0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822632A0)
  game::SetAcceptOpen(ctx.r3.u32, 0);
}
