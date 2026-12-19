// The system library's calls the game makes for system services (notification
// listeners, the system screens, achievements, the console's video region),
// answered by SBX's own services (src/system/) under --native_system.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::u32_be;

// The system's asynchronous request record (an XOVERLAPPED; the content,
// enumeration and device selector calls' too, as files::SystemOverlapped):
// `result` is 997 while the request is pending.
struct OverlappedRecord {
  static constexpr uint32_t kPending = 997;

  u32_be result;
  u32_be length;
  u32_be thread;   // The thread that started (and completes) it.
  u32_be event;    // Set when the request completes, 0 for none.
  u32_be completion_routine;
  u32_be completion_context;
  u32_be extended_error;
};
GUEST_SIZE(OverlappedRecord, 28);
GUEST_OFFSET(OverlappedRecord, event, 12);
GUEST_OFFSET(OverlappedRecord, extended_error, 24);

// One unlock of XUserWriteAchievements' list.
struct AchievementUnlock {
  u32_be user;
  u32_be id;
};
GUEST_SIZE(AchievementUnlock, 8);

namespace system_library {

// Win32 answers.
constexpr uint32_t kSuccess = 0;
constexpr uint32_t kIoPending = 997;
constexpr uint32_t kFunctionFailed = 1627;

// XNotifyCreateListener: a listener for the notification areas in `mask`.
uint32_t CreateListener(uint64_t mask);
// XNotifyGetNext, as the game's listeners call it.
bool NextNotification(uint32_t listener, uint32_t* id, uint32_t* data);

// XShowSigninUI: the sign-in screen (one profile is always signed in). Asked
// for an online profile with online play off, a dialog says so.
uint32_t ShowSignIn(uint32_t panes, uint32_t flags);
// XShowFriendsUI and XShowPlayerReviewUI: nothing to show.
uint32_t ShowFriends(uint32_t user);
uint32_t ShowPlayerReview(uint32_t user, uint64_t player);
// XShowGamerCardUI: the profile card (F4's Online settings).
uint32_t ShowProfileCard(uint32_t user, uint64_t player);
// XShowMessageBoxUI: a system dialog with the game's buttons. With a request
// record: 997 at once, the record pending until the player answers (the
// button in `answer`, or ERROR_CANCELLED in the record when they back out).
// Without one the call waits for the answer. With no overlay or request
// thread: answered at once with the focused button.
uint32_t ShowMessageBox(guest::Guest& g, uint32_t user, uint32_t title, uint32_t text,
                        uint32_t button_count, uint32_t buttons, uint32_t focus, uint32_t flags,
                        u32_be* answer, OverlappedRecord* request);
// XShowDirtyDiscErrorUI (a dialog, then the game ends) and XLaunchNewImage
// (the game ends). Neither returns.
void ShowDiscError();
void LaunchNewImage(uint32_t name, uint32_t flags);
// XUserWriteAchievements: `count` unlocks recorded; the request (if any)
// completes at once.
uint32_t WriteAchievements(guest::Guest& g, uint32_t count, const AchievementUnlock* unlocks,
                           OverlappedRecord* request);
// Whether a PAL console at 50 Hz must refuse the game (the boot's check).
bool CheckPal50();

// The request completed with success, as the system completes one at once.
void CompleteRequest(guest::Guest& g, OverlappedRecord* request);

}  // namespace system_library
}  // namespace game
