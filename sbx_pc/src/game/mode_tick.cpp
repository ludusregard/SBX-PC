// Small helpers Modes::Tick and mode changes call:
// screen fades, sign-in watch, scene target mode, presence, lstrcmpA.

#include "game/mode_tick.h"
#include "game/command_list.h"
#include "game/c_runtime.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/front_end_screens.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/network.h"
#include "game/online_requests.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/render_services.h"
#include "game/save_data.h"
#include "game/threads.h"
#include "game/type12_screens.h"
#include "game/ui_movie_text.h"
#include "game/xapi.h"

#include <climits>
#include <cmath>


namespace {
using game::SignInWatchOnModeChange;
using game::SetSceneTargetMode;
using game::SetPresenceForMode;
using game::FlipBillboardRing;
using game::TheScreenFades;

using game::ColorRect;
using game::ScreenFades;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;



// Billboards::BuildVertices writes one half while the other is drawn.
struct BillboardRing {
  u32_be half;
  u32_be count;
};
constexpr uint32_t kBillboardRing = 0x82694D78;

// SignInWatch::Update runs every pass of Modes::Tick.
struct SignInWatch {
  static constexpr int kChecks = 7;

  u32_be state;            // 0 watching (CheckIdle), else a prompt's step (Update's table).
  u32_be checks[kChecks];  // 1: off in this mode (Modes::SetChecks).
  u32_be reason;           // What CheckIdle found (0 to 6).
  u32_be previous_user_count;
  u32_be previous_users;   // The signed-in users' bits last pass.
  i32_be signed_out;       // Reason 0's flag: another user signed in or out.
  i32_be changed;          // Reason 1's flag: player 0's user or profile changed.
  i32_be remake_save;      // Player 0's save is made again at the next mode change.
  u32_be unknown_56;
};
GUEST_SIZE(SignInWatch, 60);
GUEST_OFFSET(SignInWatch, reason, 32);
GUEST_OFFSET(SignInWatch, remake_save, 52);
constexpr uint32_t kSignInWatch = 0x826AA81C;
constexpr uint32_t kRemakeSave = 0x826AA850;  // SignInWatch::remake_save

constexpr uint32_t kSignedInUsers = 0x826B7414;  // A bit per user.
constexpr uint32_t kPlayerUsers = 0x826AA884;    // Each player's controller's user.
constexpr uint32_t kUsers = 4;


constexpr uint32_t kRaceData = 0x826B580C;  // Pointer.

SignInWatch& Watch() { return *At<SignInWatch>(kSignInWatch); }

void SetAllChecks(uint32_t off) {
  for (u32_be& check : Watch().checks) {
    check = off;
  }
}



// Players::SignedInSlot: the user's index among the signed-in users, or -1.
int32_t SignedInSlot(uint32_t player) {
  const uint32_t signed_in = *At<u32_be>(kSignedInUsers);
  int32_t slot = 0;
  for (uint32_t user = 0; user < kUsers; user++) {
    if ((signed_in >> user & 1) == 0) {
      continue;
    }
    if (user == uint32_t(*guest::Element<u32_be>(kPlayerUsers, player))) {
      return slot;
    }
    slot++;
  }
  return -1;
}


// --- The notice (a message movie the sign-in watch shows) ---

// Kinds 0 to 8 (each a string, kind 2 its own movie); the movie pointers are
// OtherMovies' list (data_load.cpp).
struct Notice {
  i32_be kind;       // [0x82628080]
  i32_be next_kind;  // [0x82628084]: shown once this one has gone, -1 none.
};
constexpr uint32_t kNotice = 0x82628080;

struct NoticeMovies {
  i32_be steps[3];    // Per movie: shows less hides played, put back by Reset.
  u32_be state;       // 0 idle, 1 coming in, 2 shown, 3 going.
  i32_be ticks;       // Passes shown.
  i32_be hide_asked;  // Hide once shown 30 passes.
  uint8_t unknown_24[4];
  u32_be movies[3];
};
GUEST_OFFSET(NoticeMovies, state, 12);
GUEST_OFFSET(NoticeMovies, movies, 28);
constexpr uint32_t kNoticeMovies = 0x8280F5FC;
constexpr uint32_t kNoticeFramesSet = 0x8280F5D8;  // A word per kind: 1 once its frames are set.

constexpr int32_t kNoticeMinimumTicks = 30;
constexpr int32_t kNoticeSecondMovieKind = 2;

Notice& TheNotice() { return *At<Notice>(kNotice); }
NoticeMovies& Movies() { return *At<NoticeMovies>(kNoticeMovies); }
game::UiMovie* NoticeMovie(int index) { return At<game::UiMovie>(Movies().movies[index]); }

// The movie a kind shows in. A kind past 8 has none: the original reads a
// word of its frame there, `frame_word`.
uint32_t MovieForKind(uint32_t kind, uint32_t frame_word) {
  if (kind == uint32_t(kNoticeSecondMovieKind)) {
    return Movies().movies[1];
  }
  if (kind <= 8) {
    return Movies().movies[0];
  }
  return *At<u32_be>(frame_word);
}

void Play(Guest& g, game::UiMovie* movie, int32_t named) {
  game::UiMoviePlayNamed(g, movie, named, 0, 0, 0, 0);
}

// UiMovie::Run: 0 once the animation playing has ended.
uint32_t RunMovie(Guest& g, uint32_t movie) {
  return game::UiMovieRun(g, At<game::UiMovie>(movie), 0u);
}

// Notice::Reset (sub_8228DF80): each movie's in and out animations finished,
// and every show or hide still counted played to its end, so the movies are
// back as they started.
void ResetNoticeMovies(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  struct Animations {
    int32_t in, out;
  };
  constexpr Animations kAnimations[3] = {{2, 3}, {5, 6}, {5, 6}};
  NoticeMovies& movies = Movies();
  for (int i = 0; i < 3; i++) {
    game::UiMovie* movie = NoticeMovie(i);
    game::UiMovieFinishNamed(g, movie, kAnimations[i].in);
    game::UiMovieFinishNamed(g, movie, kAnimations[i].out);
    if (i == 1) {
      game::UiMovieFinishNamed(g, movie, 0);
    } else if (i == 2) {
      game::UiMovieFinishNamed(g, movie, 1);
      game::UiMovieFinishNamed(g, movie, 2);
    }
    while (movies.steps[i] != 0) {
      int32_t named;
      if (movies.steps[i] < 0) {
        movies.steps[i] += 1;
        named = kAnimations[i].in;
      } else {
        movies.steps[i] -= 1;
        named = kAnimations[i].out;
      }
      Play(g, movie, named);
      game::UiMovieFinishNamed(g, movie, named);
    }
  }
}

// Notice::Show (sub_8228E130): the kind's string and its movie's in
// animation.
void ShowNotice(Guest& g, uint32_t kind) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  constexpr uint32_t kStrings[9] = {7697, 7698, 37, 38, 106, 7699, 7700, 7701, 108};
  ResetNoticeMovies(g);
  NoticeMovies& movies = Movies();
  if (kind <= 8) {
    const int index = kind == uint32_t(kNoticeSecondMovieKind) ? 1 : 0;
    const uint32_t movie = movies.movies[index];
    game::UiMovieSetText(g, At<game::UiMovie>(movie), -1, 0u, kStrings[kind]);
    movies.steps[index] += 1;
    Play(g, NoticeMovie(index), index == 1 ? 5 : 2);
  }
  movies.ticks = 0;
  movies.hide_asked = 0;
}

// Notice::Hide (sub_8228E258): its movie's out animation.
void HideNotice(Guest& g, uint32_t kind) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  NoticeMovies& movies = Movies();
  movies.state = 3;
  ResetNoticeMovies(g);
  if (kind == uint32_t(kNoticeSecondMovieKind)) {
    game::UiMovie* movie = NoticeMovie(1);
    Play(g, movie, 6);
    game::UiMovieFinishNamed(g, movie, 0);
    movies.steps[1] -= 1;
  } else if (kind <= 8) {
    Play(g, NoticeMovie(0), 3);
    movies.steps[0] -= 1;
  }
  movies.hide_asked = 0;
}

// Notice::OnShown (sub_8228E330): kind 2's movie loops its animation 0.
void NoticeShown(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (TheNotice().kind != kNoticeSecondMovieKind) {
    return;
  }
  game::UiMovie* movie = NoticeMovie(1);
  Play(g, movie, 0);
  game::UiMovieMoveNamedAnimation(movie, 0, true);  // UiMovie::LoopNamed
}

// Notice::SetFramesOnce (sub_8228E398): the first time a kind is shown the
// current kind's movie gets its frames (the counts in the caller's r4 and r5).
void SetNoticeFramesOnce(Guest& g, uint32_t kind, uint32_t frames, uint32_t text_frames) {
  u32_be& set = *guest::Element<u32_be>(kNoticeFramesSet, kind);
  if (set != 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 96);
  set = 1;
  game::SetMovieFrames(MovieForKind(uint32_t(TheNotice().kind), frame.Local(80)), frames,
         text_frames);  // UiMovie::SetFrames
}

// Notice::Open (sub_8228E418)
void OpenNotice(Guest& g, uint32_t kind) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  Movies().state = 1;
  TheNotice().kind = int32_t(kind);
  ShowNotice(g, kind);
  SetNoticeFramesOnce(g, kind, 671, 673);
}

// Notice::Close (sub_8228E468): hides it once shown 30 passes (else when it
// has been); `next` (unless -1) is shown after it.
void CloseNotice(Guest& g, int32_t next) {
  if (next != -1) {
    TheNotice().next_kind = next;
  }
  if (Movies().ticks >= kNoticeMinimumTicks) {
    HideNotice(g, uint32_t(TheNotice().kind));
    return;
  }
  Movies().hide_asked = 1;
}

// Notice::Status (sub_8228DEA0): 0 idle, 1 shown (kind 2: and past its 30
// passes with no hide asked), 2 coming or going.
int32_t NoticeStatus() {
  const uint32_t state = Movies().state;
  if (state == 0) {
    return 0;
  }
  if (TheNotice().kind == kNoticeSecondMovieKind) {
    if (state == 2 && Movies().ticks >= kNoticeMinimumTicks && Movies().hide_asked == 0) {
      return 1;
    }
    return 2;
  }
  return state == 2 ? 1 : 2;
}

// Notice::Update (sub_8228E4A8)
void UpdateNotice(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  NoticeMovies& movies = Movies();
  Notice& notice = TheNotice();
  switch (movies.state) {
    case 1:
      if (RunMovie(g, MovieForKind(uint32_t(notice.kind), frame.Local(80))) == 0) {
        movies.state = 2;
        NoticeShown(g);
      }
      break;
    case 2:
      RunMovie(g, MovieForKind(uint32_t(notice.kind), frame.Local(80)));
      movies.ticks += 1;
      if (movies.ticks >= kNoticeMinimumTicks && movies.hide_asked == 1) {
        HideNotice(g, uint32_t(notice.kind));
      }
      break;
    case 3:
      if (RunMovie(g, MovieForKind(uint32_t(notice.kind), frame.Local(80))) == 0) {
        const int32_t next = notice.next_kind;
        if (next != -1) {
          notice.kind = next;
          notice.next_kind = -1;
          movies.state = 1;
          ShowNotice(g, uint32_t(next));
        } else {
          movies.state = 0;
        }
      }
      break;
    default:
      break;
  }
}

// --- The sign-in watch ---

constexpr uint32_t kSignInUserCount = 0x826B7418;
constexpr uint32_t kUsersWithProfiles = 0x826B741C;  // A bit per user.
constexpr uint32_t kProfileNames = 0x826B7130;       // 32 bytes per signed-in slot, from +14.
constexpr uint32_t kPreviousProfileName = 0x826AA7FC;  // 32 bytes (16 wide characters).
constexpr uint32_t kProfileNameBytes = 32;
constexpr uint32_t kSaveDeviceLost = 0x8280F120;
constexpr uint32_t kSaveDeviceChosen = 0x8280F118;
constexpr uint32_t kChosenUser = 0x826B6DB4;
constexpr uint32_t kSaveState = 0x826B6DC0;
// The system link's mode word block (its +4: the link list in use) and the
// other consoles (race_screens.h's LinkPeers, 384 bytes each).
struct SignInLinkMode {
  uint8_t unknown_0[4];
  u32_be list_in_use;
  uint8_t unknown_8[80];
  u32_be unknown_88;
};
GUEST_OFFSET(SignInLinkMode, unknown_88, 88);
constexpr uint32_t kLinkMode = 0x826B72E0;
struct SignInLinkPeers {
  u32_be unknown_0;
  u32_be first;
  u32_be last;
};
constexpr uint32_t kLinkPeers = 0x826B6DC4;
constexpr uint32_t kSaveWord = 0x826B65E4;
constexpr uint32_t kDeviceRequest = 0x826B5D58;  // An overlapped request: 997 while pending.
constexpr uint32_t kLinkSide = 0x826B65D8;  // A byte: this console's side.
constexpr uint32_t kSaveHandle = 0x826B6DA8;
constexpr uint32_t kSignInPrompted = 0x8262644C;
constexpr uint32_t kFadePasses = 0x82001BE4;  // .rdata: 5.
constexpr uint32_t kMapperPressedSlot = 10;

// 1 << user as the game shifts it (0 for 32 or more).
uint32_t UserBit(uint32_t user) { return (user & 63) < 32 ? 1u << (user & 31) : 0; }

uint32_t ProfileNameOf(int32_t slot) { return kProfileNames + 14 + uint32_t(slot) * kProfileNameBytes; }

// Any player's mapper (not disabled) with Accept pressed; the four looked up
// first, then asked in turn.
bool AnyPlayerAccepted(Guest& g) {
  game::ActionMapperEntry* entries[game::kPlayers];
  for (int i = 0; i < game::kPlayers; i++) {
    entries[i] = guest::Element<game::ActionMapperEntry>(
        game::kMapperEntries, *guest::Element<u32_be>(game::kPlayerEntryIndex, i));
  }
  for (game::ActionMapperEntry* entry : entries) {
    if (entry->disabled != 1 &&
        (g.CallVirtual(entry->mapper.get(), kMapperPressedSlot, uint32_t(game::kMenuAccept)) & 0xFF) != 0) {
      return true;
    }
  }
  return false;
}

// The prompts' fade out, on layer 1.
void FadeOutForPrompt() {
  game::ScreenFadesFadeOut(*At<i32_be>(kFadePasses), 0, 0, 0, 1);
}

// SignInWatch::CheckIdle (state 0): what's wrong now, if anything (reasons 0
// and 1 player 0's sign-in, 2 the storage device, 5 the link's consoles, 4 no
// profile for player 0's user), and the prompt (state 1) for it.
void CheckIdle() {
  SignInWatch& watch = Watch();
  auto prompt = [&](uint32_t reason) {
    watch.state = 1;
    watch.reason = reason;
  };
  if (watch.signed_out == 1) {
    prompt(0);
    return;
  }
  if (watch.changed == 1) {
    prompt(1);
    return;
  }
  if (watch.checks[2] == 0 && *At<i32_be>(kSaveDeviceLost) == 1) {
    prompt(2);
    return;
  }
  // Reason 5: the link list in use with no other console, or its +88 set.
  bool linked = true;
  const SignInLinkMode* link = At<SignInLinkMode>(kLinkMode);
  if (link->list_in_use != 0) {
    const SignInLinkPeers* peers = At<SignInLinkPeers>(kLinkPeers);
    linked = peers->first != peers->last;
  } else if (link->unknown_88 != 0) {
    linked = false;
  }
  if (watch.checks[5] == 0 && !linked) {
    prompt(5);
  }
  if (watch.checks[4] != 0) {
    return;
  }
  const uint32_t user_bit = UserBit(*At<u32_be>(game::kPlayerEntryIndex));
  if ((user_bit & *At<u32_be>(kUsersWithProfiles)) != 0) {
    return;
  }
  prompt(4);
}

// State 1: the prompt waits while a pad read is held (reasons 0 to 3).
void WaitForPads() {
  SignInWatch& watch = Watch();
  const uint32_t reason = watch.reason;
  if (reason >= 7) {
    return;
  }
  if (reason < 4) {
    const u32_be* holds = At<u32_be>(game::kPadReadHolds);
    if (holds[0] != 0 || holds[1] != 0) {
      return;
    }
  }
  watch.state = 2;
}

// State 2: once the mode agrees (its slot 0), the notice for the reason, and
// the wait for a press (3) or the save device (4).
void OpenPrompt(Guest& g, uint32_t mode) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  constexpr uint32_t kAllowPromptSlot = 0;
  constexpr int32_t kNoticeKinds[7] = {0, 1, 8, 8, 5, 6, 7};
  SignInWatch& watch = Watch();
  if (g.CallVirtual(At<void>(mode), kAllowPromptSlot, uint32_t(watch.reason)) != 1) {
    return;
  }
  if (watch.reason < 7) {
    OpenNotice(g, uint32_t(kNoticeKinds[watch.reason]));
  }
  const uint32_t reason = watch.reason;
  watch.state = (reason == 2 || reason == 3) ? 3 : 4;
  game::ActionMappersSetBlocked(1);
}

// State 3: a press closes the notice (the save device asked for again).
void WaitForPressDevice(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  game::ActionMappersSetBlocked(0);
  if (AnyPlayerAccepted(g)) {
    *At<i32_be>(kSaveDeviceLost) = 0;
    *At<i32_be>(game::kOnlineBackToRoom) = 1;
    game::LeaderboardReadAroundPlayer(g, 1u);  // SaveDevices::Ask
    CloseNotice(g, 2);
    Watch().state = 4;
  }
  game::ActionMappersSetBlocked(1);
}

// State 4: by the reason, a press fades out to the title (9), or the save
// device is opened (5, or 6 with the notice closed on failure).
void WaitForPress(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  SignInWatch& watch = Watch();
  const uint32_t reason = watch.reason;
  if (reason >= 7) {
    return;
  }
  if (reason == 2 || reason == 3) {
    const uint32_t device = kDeviceRequest;
    if (*At<u32_be>(device) == 997) {
      return;
    }
    const int32_t opened = int32_t(game::threads::SystemOverlappedExtendedError(g, At<game::OverlappedRecord>(device)));  // The request's result
    if (opened < 0) {
      CloseNotice(g, 3);
      watch.state = 6;
      return;
    }
    *At<uint8_t>(kLinkSide) = 0;
    *At<u32_be>(kSaveHandle) = game::xapi::TickCount();  // Its device (recompiled)
    game::LeaderboardReadPlayerRank(g, 1u);
    watch.unknown_56 = *At<u32_be>(kSaveWord);
    At<SignInLinkMode>(kLinkMode)->unknown_88 = 0;
    game::network::AcceptInvite(g);  // r5 to r9 as left
    watch.state = 5;
    return;
  }
  game::ActionMappersSetBlocked(0);
  if (AnyPlayerAccepted(g)) {
    FadeOutForPrompt();
    watch.state = 9;
  }
  game::ActionMappersSetBlocked(1);
  *At<u32_be>(kSignInPrompted) = reason < 2 ? 1 : 0;
}

// State 5: the save device's answer: 8 to fade out, else 6 with the notice
// closed for kind 3.
void WaitForSaveDevice(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  u32_be* answer = At<u32_be>(frame.Local(80));
  *answer = 0;
  if (game::OnlineEventsPoll(g, answer) != 1) {  // SaveDevices::Poll
    return;
  }
  if (*answer == 1) {
    Watch().state = 8;
    return;
  }
  CloseNotice(g, 3);
  Watch().state = 6;
}

// State 6: once the notice is up, player 0's Accept closes it (7).
void WaitForAccept(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (NoticeStatus() != 1) {
    return;
  }
  game::ActionMappersSetBlocked(0);
  game::ActionMapperEntry* entry = guest::Element<game::ActionMapperEntry>(
      game::kMapperEntries, *At<u32_be>(game::kPlayerEntryIndex));
  if (entry->disabled != 1 &&
      (g.CallVirtual(entry->mapper.get(), kMapperPressedSlot, uint32_t(game::kMenuAccept)) & 0xFF) != 0) {
    CloseNotice(g, -1);
    Watch().state = 7;
  }
  game::ActionMappersSetBlocked(1);
}

// State 7: once the notice has gone, back to watching (the mode's slot 2 told).
void FinishPrompt(Guest& g, uint32_t mode) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  constexpr uint32_t kPromptDoneSlot = 2;
  const int32_t status = NoticeStatus();
  if (status != 0) {
    return;
  }
  Watch().state = 0;
  game::ActionMappersSetBlocked(status);
  g.CallVirtual(At<void>(mode), kPromptDoneSlot, uint32_t(Watch().reason));
  *At<i32_be>(game::kOnlineBackToRoom) = 0;
  *At<u32_be>(kSaveState) = 0;
  *At<u32_be>(kSaveWord) = Watch().unknown_56;
}

// State 8: once the notice is up, the fade out (9), player 0's controller
// back to the chosen user's, and the save made again at the mode change.
void ChooseUser(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (NoticeStatus() != 1) {
    return;
  }
  Watch().state = 9;
  FadeOutForPrompt();
  const uint32_t chosen = *At<u32_be>(kChosenUser);
  if (chosen != *At<u32_be>(game::kPlayerEntryIndex)) {
    game::AssignController(0, chosen);
  }
  Watch().remake_save = 1;
  *At<u32_be>(kSaveState) = 0;
  *At<i32_be>(kSaveDeviceChosen) = 1;
}

// State 9: once layer 1 has faded out, the mode's slot 1 (10: done).
void WaitForFade(Guest& g, uint32_t mode) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  constexpr uint32_t kFadedSlot = 1;
  if (TheScreenFades().alpha[1] != 255) {
    return;
  }
  g.CallVirtual(At<void>(mode), kFadedSlot, uint32_t(Watch().reason));
  Watch().state = 10;
}

// Player 0's profile name into `name` (zeros when not signed in).
void CopyProfileName(Guest& g, uint32_t name) {
  if (SignedInSlot(0) >= 0) {
    game::crt::CopyWideString(name, ProfileNameOf(SignedInSlot(0)));  // wcscpy
  } else {
    for (uint32_t i = 0; i < kProfileNameBytes; i++) {
      At<uint8_t>(name)[i] = 0;
    }
  }
}

// SignInWatch::Update: notes sign-in changes for player 0, then runs the
// state's step. `mode` is the mode's interface at +32 (0 for none).
void UpdateSignInWatch(Guest& g, uint32_t mode_object) {
  guest::StackFrame frame(g.ctx, 224);
  SignInWatch& watch = Watch();
  const uint32_t mode = mode_object != 0 ? mode_object + 32 : 0;
  const uint32_t user_bit = UserBit(*At<u32_be>(game::kPlayerEntryIndex));
  const uint32_t name = frame.Local(80);
  CopyProfileName(g, name);

  const uint32_t previous = watch.previous_users;
  const uint32_t signed_in = *At<u32_be>(kSignedInUsers);
  const bool was_signed_in = (previous & user_bit) == user_bit;
  if (!was_signed_in && previous != signed_in) {
    if (watch.previous_user_count <= *At<u32_be>(kSignInUserCount)) {
      watch.signed_out = 1;
    } else {
      watch.changed = 1;
    }
  }
  if (was_signed_in) {
    if ((user_bit & signed_in) == 0 ||
        game::crt::Wcscmp(guest::At<guest::u16_be>(kPreviousProfileName),
                          guest::At<guest::u16_be>(name)) != 0) {  // wcscmp
      watch.changed = 1;
    }
  }
  if (watch.checks[0] == 1) {
    watch.signed_out = 0;
  }
  if (watch.checks[1] == 1) {
    watch.changed = 0;
  }

  switch (watch.state) {
    case 0: CheckIdle(); break;
    case 1: WaitForPads(); break;
    case 2: OpenPrompt(g, mode); break;
    case 3: WaitForPressDevice(g); break;
    case 4: WaitForPress(g); break;
    case 5: WaitForSaveDevice(g); break;
    case 6: WaitForAccept(g); break;
    case 7: FinishPrompt(g, mode); break;
    case 8: ChooseUser(g); break;
    case 9: WaitForFade(g, mode); break;
    default: break;
  }
  if (watch.state - 3 <= 6) {
    UpdateNotice(g);
  }

  watch.previous_user_count = *At<u32_be>(kSignInUserCount);
  watch.previous_users = *At<u32_be>(kSignedInUsers);
  if (SignedInSlot(0) >= 0) {
    game::crt::CopyWideString(kPreviousProfileName, ProfileNameOf(SignedInSlot(0)));  // wcscpy
  } else {
    game::crt::FillMemory(kPreviousProfileName, 0u, kProfileNameBytes);  // memset
  }
}

// --- The screen fades' update ---

constexpr uint32_t kFadeKeys[ScreenFades::kLayers] = {666, 674};  // [0x82001BEC]: the layers' sort keys.
constexpr float kScissorDepth = -10000.0f;  // [0x82001BF8]
constexpr float kCommand1Depth = -9000.0f;  // [0x82001BF4]
constexpr uint32_t kFadeRecordTarget = 0x826AA8E0;  // ColorRect::Record's r4.

// A layer's step: a fade in's alpha down with its passes left, a fade out's
// up (255 at its last pass).
void StepFade(ScreenFades& fades, int layer) {
  const int32_t in = fades.in_count[layer];
  if (in > 0) {
    const int32_t duration = fades.in_duration[layer];
    fades.in_count[layer] = in - 1;
    const float step = 255.0f / float(duration);
    fades.alpha[layer] = base::TruncateToInt32(step * float(in - 1));
  }
  const int32_t out = fades.out_count[layer];
  if (out > 0) {
    fades.out_count[layer] = out - 1;
    if (out - 1 == 0) {
      fades.alpha[layer] = 255;
    } else {
      const int32_t duration = fades.out_duration[layer];
      const float step = 255.0f / float(duration);
      fades.alpha[layer] = base::TruncateToInt32(step * float(duration - (out - 1)));
    }
  }
}

game::CommandChunkHeader* AddChunkHeader(Guest& g, uint32_t list) {
  auto* header = At<game::CommandChunkHeader>(game::CommandListTake(g, At<game::CommandList>(list), 1u));  // CommandList::AllocateSlots
  header->kind = 5;
  header->link = 0;
  return header;
}

game::Command* AddFadeCommand(Guest& g, uint32_t list, uint32_t command) {
  auto* slot = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
  slot->argument = 0;
  slot->command = command;
  slot->count = 1;
  return slot;
}

void AddChunkEnd(Guest& g, uint32_t list) {
  auto* end = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
  end->count = 0;
  end->command = 36;
  end->argument = 0;
}

void SubmitChunk(Guest& g, uint32_t queue, game::CommandChunkHeader* chunk, uint32_t key,
                 float depth) {
  g.ctx.fpscr.disableFlushMode();
  g.ctx.f1.f64 = double(depth);
  g.CallVirtual(At<void>(queue), game::RenderQueueSlots::kSubmit, chunk, key);
}

// ScreenFades::RecordScissor (sub_8209CF88): a chunk with the full-screen
// scissor (command 31), and one with command 1 (200), queued at `key`.
void RecordFadeScissor(Guest& g, uint32_t key) {
  struct Rect16 {
    guest::u16_be x, y, width, height;
  };
  void* manager = At<void>(*At<u32_be>(game::kRenderManager));
  const uint32_t list = g.CallVirtual(At<void>(g.CallVirtual(manager, game::RenderManagerSlots::kScene)),
                                      game::RenderSceneSlots::kCommandList);
  manager = At<void>(*At<u32_be>(game::kRenderManager));
  const uint32_t queue = g.CallVirtual(At<void>(g.CallVirtual(manager, game::RenderManagerSlots::kScene)),
                                       game::RenderSceneSlots::kRenderQueue);
  game::CommandListOpenChunk(g, At<game::CommandList>(list));  // CommandList::OpenChunk
  game::CommandChunkHeader* header = AddChunkHeader(g, list);
  AddFadeCommand(g, list, 31);
  Rect16* scissor = At<Rect16>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
  scissor->x = 0;
  scissor->y = 0;
  scissor->width = 1280;
  scissor->height = 720;
  AddChunkEnd(g, list);
  game::CommandListCloseChunk(At<game::CommandList>(list));  // CommandList::CloseChunk
  SubmitChunk(g, queue, header, key, kScissorDepth);

  game::CommandListOpenChunk(g, At<game::CommandList>(list));
  header = AddChunkHeader(g, list);
  AddFadeCommand(g, list, 1);
  u32_be* value = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
  value[1] = 0;
  value[0] = 200;
  AddChunkEnd(g, list);
  game::CommandListCloseChunk(At<game::CommandList>(list));
  SubmitChunk(g, queue, header, key, kCommand1Depth);
}

// --- ColorRect::RecordFlat ---

// The 2D draws' render queue and command list.
struct FlatDraw {
  u32_be queue;
  u32_be list;
};
constexpr uint32_t kFlatDraw = 0x826C7E78;

// A render state slot: the state and its value.
void AddState(Guest& g, uint32_t list, uint32_t state, uint32_t value) {
  u32_be* slot = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
  slot[0] = state;
  slot[1] = value;
}

// ColorRect::RecordFlat: the rectangle (the rect's position and size in
// pixels) as a 4-vertex strip in its color, alpha blended when its alpha is
// above 0, queued at `key`.
void RecordFlatRect(Guest& g, const ColorRect* rect, uint32_t key) {
  FlatDraw* draw = At<FlatDraw>(kFlatDraw);
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(draw->list)));  // CommandList::OpenChunk
  game::CommandChunkHeader* header = AddChunkHeader(g, draw->list);
  game::Command* states = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  if (int32_t(uint32_t(rect->color[3])) > 0) {
    states->argument = 0;
    states->count = 5;
    states->command = 1;
    AddState(g, draw->list, 56, 6);
    AddState(g, draw->list, 96, 0);
    AddState(g, draw->list, 60, 1);
    AddState(g, draw->list, 72, 6);
    AddState(g, draw->list, 76, 7);
  } else {
    states->argument = 0;
    states->count = 3;
    states->command = 1;
    AddState(g, draw->list, 56, 6);
    AddState(g, draw->list, 96, 0);
    AddState(g, draw->list, 60, 0);
  }
  AddFadeCommand(g, draw->list, 13);
  game::Command* primitive = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  primitive->command = 6;
  primitive->count = 1;
  primitive->argument = 0;
  game::Command* vertex_count = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  vertex_count->command = 5;
  vertex_count->count = 4;
  vertex_count->argument = 0;
  game::PrimitiveVertex* vertices = At<game::PrimitiveVertex>(game::CommandListTakeVertices(g, At<game::CommandList>(uint32_t(draw->list)), 4u, 0u));  // CommandList::AllocateVertices

  const int32_t left = rect->unknown_80;
  const int32_t top = rect->unknown_84;
  const float x0 = float(left);
  const float y0 = float(top);
  const float x1 = float(int32_t(uint32_t(left) + uint32_t(int32_t(rect->width))));
  const float y1 = float(int32_t(uint32_t(top) + uint32_t(int32_t(rect->height))));
  const float corners[4][2] = {{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}};  // A strip.
  for (int i = 0; i < 4; i++) {
    vertices[i].x = corners[i][0];
    vertices[i].y = corners[i][1];
    vertices[i].z = 1.0f;
    const uint32_t alpha = rect->color[3];
    const uint32_t red = rect->color[0] & 0xFF;
    const uint32_t green = rect->color[1] & 0xFF;
    const uint32_t blue = rect->color[2] & 0xFF;
    vertices[i].color = alpha << 24 | red << 16 | green << 8 | blue;
  }

  AddFadeCommand(g, draw->list, 15);
  game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u);  // A slot left as it is.
  AddChunkEnd(g, draw->list);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(draw->list)));  // CommandList::CloseChunk
  SubmitChunk(g, draw->queue, header, key, 0.0f);
}

// ColorRect::RecordOutline (sub_821787A8): ColorRect::Record's kind 1: the
// rectangle's outline as a 5-vertex line strip in its color (no blend
// states), queued at `key`.
void RecordOutlineRect(Guest& g, const ColorRect* rect, uint32_t key) {
  FlatDraw* draw = At<FlatDraw>(kFlatDraw);
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(draw->list)));  // CommandList::OpenChunk
  game::CommandChunkHeader* header = AddChunkHeader(g, draw->list);
  game::Command* states = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  states->argument = 0;
  states->count = 2;
  states->command = 1;
  AddState(g, draw->list, 96, 0);
  AddState(g, draw->list, 60, 0);
  AddFadeCommand(g, draw->list, 13);
  AddFadeCommand(g, draw->list, 3);
  game::Command* vertex_count = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  vertex_count->command = 5;
  vertex_count->count = 5;
  vertex_count->argument = 0;
  game::PrimitiveVertex* vertices = At<game::PrimitiveVertex>(game::CommandListTakeVertices(g, At<game::CommandList>(uint32_t(draw->list)), 5u, 0u));  // CommandList::AllocateVertices

  const int32_t left = rect->unknown_80;
  const int32_t top = rect->unknown_84;
  const float x0 = float(left);
  const float y0 = float(top);
  const float y1 = float(int32_t(uint32_t(int32_t(rect->height)) + uint32_t(top)));
  const float x1 = float(int32_t(uint32_t(int32_t(rect->width)) + uint32_t(left)));
  const float corners[5][2] = {{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}, {x0, y0}};
  for (int i = 0; i < 5; i++) {
    vertices[i].x = corners[i][0];
    vertices[i].y = corners[i][1];
    vertices[i].z = 1.0f;
    const uint32_t alpha = rect->color[3];
    const uint32_t red = rect->color[0] & 0xFF;
    const uint32_t green = rect->color[1] & 0xFF;
    const uint32_t blue = rect->color[2] & 0xFF;
    vertices[i].color = alpha << 24 | red << 16 | green << 8 | blue;
  }

  AddFadeCommand(g, draw->list, 15);
  game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u);  // A slot left as it is.
  AddChunkEnd(g, draw->list);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(draw->list)));  // CommandList::CloseChunk
  SubmitChunk(g, draw->queue, header, key, 0.0f);
}

// TexturedRect::RecordFlat (sub_82178AE8, also its Record, sub_8217A280): the
// rectangle as a 4-vertex strip showing its texture's corners, alpha
// blended when it asks, queued at `key`.
void RecordTexturedRect(Guest& g, const game::TexturedRect* rect, uint32_t key) {
  FlatDraw* draw = At<FlatDraw>(kFlatDraw);
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(draw->list)));  // CommandList::OpenChunk
  game::CommandChunkHeader* header = AddChunkHeader(g, draw->list);
  game::Command* texture = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  texture->argument = 0;
  texture->command = 4;
  texture->count = 1;
  u32_be* texture_slot = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  texture_slot[0] = 0;
  texture_slot[1] = rect->texture;
  game::Command* states = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  states->command = 1;
  states->count = 5;
  states->argument = 0;
  const bool blended = rect->blended != 0;
  AddState(g, draw->list, 56, 6);
  AddState(g, draw->list, 96, 0);
  AddState(g, draw->list, 60, blended ? 1 : 0);
  AddState(g, draw->list, 72, blended ? 6 : 1);
  AddState(g, draw->list, 76, blended ? 7 : 0);
  game::Command* samplers = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  samplers->argument = 0;
  samplers->command = 2;
  samplers->count = 2;
  for (uint32_t sampler_state : {20u, 16u}) {
    u32_be* slot = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
    slot[0] = 0;
    slot[1] = sampler_state;
    slot[2] = 1;
  }
  AddFadeCommand(g, draw->list, 13);
  game::Command* primitive = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  primitive->command = 6;
  primitive->count = 1;
  primitive->argument = 2;
  game::Command* vertex_count = At<game::Command>(game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u));
  vertex_count->command = 5;
  vertex_count->count = 4;
  vertex_count->argument = 0;
  game::PrimitiveVertex* vertices = At<game::PrimitiveVertex>(game::CommandListTakeVertices(g, At<game::CommandList>(uint32_t(draw->list)), 4u, 0u));  // CommandList::AllocateVertices

  const int32_t left = rect->left;
  const int32_t top = rect->top;
  const float x0 = float(left);
  const float y0 = float(top);
  const float x1 = float(int32_t(uint32_t(int32_t(rect->width)) + uint32_t(left)));
  const float y1 = float(int32_t(uint32_t(int32_t(rect->height)) + uint32_t(top)));
  const float corners[4][2] = {{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}};  // A strip.
  const float u[4] = {rect->u0, rect->u1, rect->u0, rect->u1};
  const float v[4] = {rect->v0, rect->v0, rect->v1, rect->v1};
  for (int i = 0; i < 4; i++) {
    vertices[i].x = corners[i][0];
    vertices[i].y = corners[i][1];
    vertices[i].z = 1.0f;
    vertices[i].color = 0xFFFFFFFFu;
    vertices[i].u = u[i];
    vertices[i].v = v[i];
  }

  AddFadeCommand(g, draw->list, 15);
  game::CommandListTake(g, At<game::CommandList>(uint32_t(draw->list)), 1u);  // A slot left as it is.
  AddChunkEnd(g, draw->list);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(draw->list)));  // CommandList::CloseChunk
  SubmitChunk(g, draw->queue, header, key, 0.0f);
}

// ScreenFades::Update: each layer stepped (layer 0 only while layer 1 is
// idle) and drawn as a full-screen rectangle while its alpha is above 0.
// True while a fade is running. The rectangle's +76 is the original's frame
// word, never written.
bool UpdateScreenFades(Guest& g) {
  constexpr uint32_t kFrameBytes = 416;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  ScreenFades& fades = TheScreenFades();
  ColorRect* rect = At<ColorRect>(frame.Local(112));
  for (int layer = 0; layer < ScreenFades::kLayers; layer++) {
    if (layer == 1 || (fades.in_count[1] == 0 && fades.out_count[1] == 0)) {
      StepFade(fades, layer);
    }
    game::Vector* rows[4] = {&rect->transform.right, &rect->transform.up,
                             &rect->transform.forward, &rect->transform.position};
    for (int row = 0; row < 4; row++) {
      *rows[row] = {row == 0 ? 1.0f : 0.0f, row == 1 ? 1.0f : 0.0f, row == 2 ? 1.0f : 0.0f,
                    row == 3 ? 1.0f : 0.0f};
    }
    rect->kind = 0;
    rect->unknown_68 = 0;
    rect->unknown_80 = 0;
    rect->unknown_84 = 0;
    rect->unknown_72 = 2;
    rect->width = 1280;
    rect->height = 720;
    rect->color[0] = uint32_t(int32_t(fades.colors[layer].red));
    rect->color[1] = uint32_t(int32_t(fades.colors[layer].green));
    rect->color[2] = uint32_t(int32_t(fades.colors[layer].blue));
    const int32_t alpha = fades.alpha[layer];
    rect->color[3] = uint32_t(alpha);
    if (alpha > 0) {
      RecordFadeScissor(g, kFadeKeys[layer]);
      game::ColorRectRecord(g, rect, kFadeKeys[layer] + 1);  // ColorRect::Record
    }
  }
  return (fades.out_count[0] | fades.in_count[0]) != 0 ||
         (fades.out_count[1] | fades.in_count[1]) != 0;
}

// Modes::SetChecks: type 1 (the race) goes by the play mode and the stage.
void SetChecks(Guest& g, int32_t type) {
  u32_be* checks = Watch().checks;
  if (type == 1) {
    game::RaceData* race = At<game::RaceData>(*At<u32_be>(kRaceData));
    guest::StackFrame frame(g.ctx, 176);
    const uint32_t stage_address = frame.Local(80);
    game::StagesCopy(g, At<game::Stage>(stage_address), &race->stages, -1);
    const uint32_t play_mode = At<game::RaceData>(*At<u32_be>(kRaceData))->play_mode;
    if (play_mode == 0) {
      checks[4] = 1;
      checks[5] = 1;
      checks[6] = 1;
      checks[0] = 1;
      checks[1] = 1;
      checks[2] = 0;
      checks[3] = 0;
      return;
    }
    SetAllChecks(0);
    if (play_mode == game::RaceData::kPlaySystemLink) {
      if (At<game::Stage>(stage_address)->unknown_0 == 1) {
        checks[5] = 1;
        checks[6] = 1;
      }
      return;
    }
    checks[4] = 1;
    checks[5] = 1;
    checks[6] = 1;
    return;
  }
  const bool menus = type == 2 || type == 3 || (type >= 5 && type <= 10) || type == 12;
  if (menus) {
    SetAllChecks(0);
    checks[4] = 1;
    checks[5] = 1;
    checks[6] = 1;
    return;
  }
  SetAllChecks(1);  // Type 4 and any other.
}

// lstrcmpA: CompareStringA less 2, with a byte compare when that fails.
int32_t Lstrcmp(Guest& g, uint32_t first, uint32_t second) {
  const int32_t compared = int32_t(game::xapi::CompareText(g, 0u, first, -1, second, -1));  // CompareStringA
  if (compared != 0) {
    return compared - 2;
  }
  if (first == 0) {
    return second != 0 ? -1 : 0;
  }
  if (second == 0) {
    return 1;
  }
  const uint8_t* a = At<uint8_t>(first);
  const uint8_t* b = At<uint8_t>(second);
  for (;; a++, b++) {
    const int32_t difference = int32_t(*a) - int32_t(*b);
    if (*a == 0 || difference != 0) {
      return difference;
    }
  }
}



}  // namespace

namespace game {

// Modes::SetChecks
void ModesSetChecks(Guest& g, int32_t type) { ::SetChecks(g, type); }

// ScreenFades::FadeIn: the other layer is cleared.
void ScreenFadesFadeIn(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer) {
  ScreenFades& fades = TheScreenFades();
  fades.in_duration[layer] = passes;
  fades.in_count[layer] = passes;
  fades.out_count[layer] = 0;
  fades.alpha[layer] = 0;
  fades.colors[layer] = {red, green, blue};
  const uint32_t other = layer == 0 ? 1 : 0;
  fades.in_count[other] = 0;
  fades.out_count[other] = 0;
  fades.alpha[other] = 0;
}

// ScreenFades::FadeOut: the other layer is left as it is.
void ScreenFadesFadeOut(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer) {
  ScreenFades& fades = TheScreenFades();
  fades.colors[layer] = {red, green, blue};
  fades.out_count[layer] = passes;
  fades.out_duration[layer] = passes;
  fades.in_count[layer] = 0;
  fades.alpha[layer] = 0;
}

// ActionMappers::SetBlocked
void ActionMappersSetBlocked(int32_t blocked) {
  for (int player = 0; player < game::kPlayers; player++) {
    guest::Element<game::ActionMapperEntry>(game::kMapperEntries, player)->disabled = blocked;
  }
}

ScreenFades& TheScreenFades() { return *At<ScreenFades>(game::kScreenFades); }
bool FadesDone() {
  const ScreenFades& fades = TheScreenFades();
  return (fades.out_count[0] | fades.in_count[0]) == 0;
}

// Billboards::FlipRing
void FlipBillboardRing() {
  BillboardRing& ring = *At<BillboardRing>(kBillboardRing);
  const uint32_t half = ring.half;
  ring.count = 0;
  ring.half = half == 0 ? 1 : 0;
}

// Presence::SetForMode: player 0's presence through XUserSetContextEx's
// wrapper. Type 1 (the race) sets nothing.
void SetPresenceForMode(Guest& g, uint32_t type) {
  constexpr uint32_t kContextMode = 0;
  constexpr uint32_t kContextPresence = 0x8001;
  const uint32_t user = *At<u32_be>(kPlayerUsers);
  int32_t mode_context = -1;  // -1: context 0 left alone.
  uint32_t presence = 1;
  switch (type) {
    case 1:
      return;
    case 2:
    case 3:
    case 5:
    case 9:
      mode_context = 0;
      break;
    case 6:
      mode_context = 1;
      break;
    case 7:
      mode_context = 2;
      break;
    case 8:
      mode_context = 4;
      break;
    case 12:
      mode_context = 3;
      break;
    default:
      presence = 0;  // 4, 10, 11 and any other.
      break;
  }
  // The wrapper also reads r8, left as the caller had it.
  if (mode_context >= 0) {
    game::xapi::SetUserContext(g, user, kContextMode, uint32_t(mode_context));
  }
  game::xapi::SetUserContext(g, user, kContextPresence, presence);
}

// Modes::SetSceneTargetMode
void SetSceneTargetMode(uint32_t type) {
  uint32_t mode = 0;
  switch (type) {
    case 1:
      mode = 1;
      break;
    case 3:
      mode = 3;
      break;
    case 2:
    case 5:
    case 6:
    case 7:
    case 8:
    case 12:
      mode = 4;
      break;
    default:
      break;
  }
  At<game::SceneTarget>(*At<u32_be>(game::kSceneTarget))->mode = mode;
}

// SignInWatch::Update
void SignInWatchUpdate(Guest& g, uint32_t mode) { UpdateSignInWatch(g, mode); }

// ScreenFades::Update
bool ScreenFadesUpdate(Guest& g) { return UpdateScreenFades(g); }

// SignInWatch::OnModeChange
void SignInWatchOnModeChange(Guest& g) {
  if (*At<i32_be>(kRemakeSave) == 1) {
    game::SaveDataDelete(g, 0);  // SaveData::Delete
    game::CreateSave(g, 0);  // SaveData::Create
  }
  Watch().state = 0;
  SetAllChecks(0);
  *At<u32_be>(kRemakeSave) = 0;
}

}  // namespace game

#define SBX_MODE_TICK_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

// ScreenFades::Init
extern "C" GUEST_FUNC(sub_8209CF08) {
  SBX_MODE_TICK_FALLBACK(sub_8209CF08)
  TheScreenFades() = ScreenFades{};
}

// ActionMappers::SetBlocked
extern "C" GUEST_FUNC(sub_8209F450) {
  SBX_MODE_TICK_FALLBACK(sub_8209F450)
  game::ActionMappersSetBlocked(ctx.r3.s32);
}

// Billboards::FlipRing
extern "C" GUEST_FUNC(sub_8209BE38) {
  SBX_MODE_TICK_FALLBACK(sub_8209BE38)
  FlipBillboardRing();
}

// ScreenFades::FadeIn and FadeOut: r3 the passes, r4 to r6 the color, r7
// the layer. r3 is left as it came.
extern "C" GUEST_FUNC(sub_8209D158) {
  SBX_MODE_TICK_FALLBACK(sub_8209D158)
  game::ScreenFadesFadeIn(ctx.r3.s32, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32);
}

extern "C" GUEST_FUNC(sub_8209D1E8) {
  SBX_MODE_TICK_FALLBACK(sub_8209D1E8)
  game::ScreenFadesFadeOut(ctx.r3.s32, ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.u32);
}

// SignInWatch::OnModeChange
extern "C" GUEST_FUNC(sub_8209E920) {
  SBX_MODE_TICK_FALLBACK(sub_8209E920)
  SignInWatchOnModeChange(g);
}

// Players::SignedInSlot
int32_t game::PlayersSignedInSlot(uint32_t player) { return SignedInSlot(player); }

extern "C" GUEST_FUNC(sub_8209F750) {
  SBX_MODE_TICK_FALLBACK(sub_8209F750)
  ctx.r3.s64 = game::PlayersSignedInSlot(ctx.r3.u32);
}

// Modes::SetSceneTargetMode: r4 the type.
extern "C" GUEST_FUNC(sub_821068C8) {
  SBX_MODE_TICK_FALLBACK(sub_821068C8)
  SetSceneTargetMode(ctx.r4.u32);
}

// Modes::SetSceneTargetMode's type 3 (reached only from its switch).
extern "C" GUEST_FUNC(sub_82106900) {
  SBX_MODE_TICK_FALLBACK(sub_82106900)
  SetSceneTargetMode(3);
}

// Modes::SetChecks: r4 the type.
extern "C" GUEST_FUNC(sub_821069F0) {
  SBX_MODE_TICK_FALLBACK(sub_821069F0)
  SetChecks(g, ctx.r4.s32);
}

// lstrcmpA
int32_t game::LstrcmpA(Guest& g, uint32_t first,
                       uint32_t second) { return Lstrcmp(g, first, second); }

extern "C" GUEST_FUNC(sub_82293B78) {
  SBX_MODE_TICK_FALLBACK(sub_82293B78)
  ctx.r3.s64 = game::LstrcmpA(g, ctx.r3.u32, ctx.r4.u32);
}

// Presence::SetForMode
extern "C" GUEST_FUNC(sub_82290868) {
  SBX_MODE_TICK_FALLBACK(sub_82290868)
  SetPresenceForMode(g, ctx.r3.u32);
}

// ColorRect::Record: r4 to r9 passed on as they came (only r5, the sort key, read).
void game::ColorRectRecord(Guest& g, const ColorRect* rect, uint32_t key) {
  if (rect->kind == 0) {
    RecordFlatRect(g, rect, key);
  } else if (rect->kind == 1) {
    RecordOutlineRect(g, rect, key);
  }
}

extern "C" GUEST_FUNC(sub_8217A260) {
  SBX_MODE_TICK_FALLBACK(sub_8217A260)
  game::ColorRectRecord(g, At<ColorRect>(ctx.r3.u32), ctx.r5.u32);
}

// ColorRect::RecordOutline: r3 the rect, r5 the sort key.
extern "C" GUEST_FUNC(sub_821787A8) {
  SBX_MODE_TICK_FALLBACK(sub_821787A8)
  RecordOutlineRect(g, At<ColorRect>(ctx.r3.u32), ctx.r5.u32);
}

// TexturedRect::RecordFlat and TexturedRect::Record (which goes straight on to
// it): r3 the rect, r5 the sort key.
extern "C" GUEST_FUNC(sub_82178AE8) {
  SBX_MODE_TICK_FALLBACK(sub_82178AE8)
  RecordTexturedRect(g, At<game::TexturedRect>(ctx.r3.u32), ctx.r5.u32);
}
void game::TexturedRectRecord(Guest& g, const TexturedRect* rect, uint32_t key) {
  RecordTexturedRect(g, rect, key);
}

extern "C" GUEST_FUNC(sub_8217A280) {
  SBX_MODE_TICK_FALLBACK(sub_8217A280)
  game::TexturedRectRecord(g, At<game::TexturedRect>(ctx.r3.u32), ctx.r5.u32);
}

// FlatDraw::Set: r3 the render queue, r4 the command list the 2D draws use.
void game::FlatDrawSet(uint32_t queue, uint32_t list) {
  FlatDraw* draw = At<FlatDraw>(kFlatDraw);
  draw->queue = queue;
  draw->list = list;
}

extern "C" GUEST_FUNC(sub_82176B78) {
  SBX_MODE_TICK_FALLBACK(sub_82176B78)
  game::FlatDrawSet(ctx.r3.u32, ctx.r4.u32);
}

// --- The sign-in watch and its notice ---

// SignInWatch::Update: r4 the mode (0 for none).
extern "C" GUEST_FUNC(sub_8209F000) {
  SBX_MODE_TICK_FALLBACK(sub_8209F000)
  game::SignInWatchUpdate(g, ctx.r4.u32);
}

// Its steps: r4 the mode's interface at +32 (those that use it).
extern "C" GUEST_FUNC(sub_8209EE90) {
  SBX_MODE_TICK_FALLBACK(sub_8209EE90)
  CheckIdle();
}

extern "C" GUEST_FUNC(sub_8209E628) {
  SBX_MODE_TICK_FALLBACK(sub_8209E628)
  WaitForPads();
}

extern "C" GUEST_FUNC(sub_8209E678) {
  SBX_MODE_TICK_FALLBACK(sub_8209E678)
  OpenPrompt(g, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8209E998) {
  SBX_MODE_TICK_FALLBACK(sub_8209E998)
  WaitForPressDevice(g);
}

extern "C" GUEST_FUNC(sub_8209EAE0) {
  SBX_MODE_TICK_FALLBACK(sub_8209EAE0)
  WaitForPress(g);
}

extern "C" GUEST_FUNC(sub_8209E868) {
  SBX_MODE_TICK_FALLBACK(sub_8209E868)
  WaitForSaveDevice(g);
}

extern "C" GUEST_FUNC(sub_8209EE00) {
  SBX_MODE_TICK_FALLBACK(sub_8209EE00)
  WaitForAccept(g);
}

extern "C" GUEST_FUNC(sub_8209E748) {
  SBX_MODE_TICK_FALLBACK(sub_8209E748)
  FinishPrompt(g, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8209E7D0) {
  SBX_MODE_TICK_FALLBACK(sub_8209E7D0)
  ChooseUser(g);
}

extern "C" GUEST_FUNC(sub_8209E8C8) {
  SBX_MODE_TICK_FALLBACK(sub_8209E8C8)
  WaitForFade(g, ctx.r4.u32);
}

// The notice: Status returns 0, 1 or 2; Open, Close, Show and Hide take the
// kind in r3 (Close: the next, or -1).
extern "C" GUEST_FUNC(sub_8228DEA0) {
  SBX_MODE_TICK_FALLBACK(sub_8228DEA0)
  ctx.r3.u64 = uint64_t(int64_t(NoticeStatus()));
}

extern "C" GUEST_FUNC(sub_8228DF80) {
  SBX_MODE_TICK_FALLBACK(sub_8228DF80)
  ResetNoticeMovies(g);
}

extern "C" GUEST_FUNC(sub_8228E130) {
  SBX_MODE_TICK_FALLBACK(sub_8228E130)
  ShowNotice(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228E258) {
  SBX_MODE_TICK_FALLBACK(sub_8228E258)
  HideNotice(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228E330) {
  SBX_MODE_TICK_FALLBACK(sub_8228E330)
  NoticeShown(g);
}

// Notice::SetFramesOnce: r3 the kind, r4 and r5 the frame counts.
extern "C" GUEST_FUNC(sub_8228E398) {
  SBX_MODE_TICK_FALLBACK(sub_8228E398)
  SetNoticeFramesOnce(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8228E418) {
  SBX_MODE_TICK_FALLBACK(sub_8228E418)
  OpenNotice(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228E468) {
  SBX_MODE_TICK_FALLBACK(sub_8228E468)
  CloseNotice(g, ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_8228E4A8) {
  SBX_MODE_TICK_FALLBACK(sub_8228E4A8)
  UpdateNotice(g);
}

// ScreenFades::Update: returns 1 while a fade runs.
extern "C" GUEST_FUNC(sub_8209D250) {
  SBX_MODE_TICK_FALLBACK(sub_8209D250)
  ctx.r3.u64 = game::ScreenFadesUpdate(g) ? 1 : 0;
}

// ScreenFades::RecordScissor: r3 the layer's sort key.
extern "C" GUEST_FUNC(sub_8209CF88) {
  SBX_MODE_TICK_FALLBACK(sub_8209CF88)
  RecordFadeScissor(g, ctx.r3.u32);
}

// ColorRect::RecordFlat: r3 the rect, r5 the sort key (r4 to r9 reach its
// first callee as they came).
extern "C" GUEST_FUNC(sub_821783C0) {
  SBX_MODE_TICK_FALLBACK(sub_821783C0)
  RecordFlatRect(g, At<ColorRect>(ctx.r3.u32), ctx.r5.u32);
}
