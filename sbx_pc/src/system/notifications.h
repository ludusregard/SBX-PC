// SBX's system notifications: the queue the game's listeners read (sign-in,
// system UI, storage and network changes), in place of the console's. Ids and
// data are the console's, so the game's code reads them unchanged.
//
// Any thread. Listeners live until closed; the game keeps its handles in guest
// memory, so they're plain numbers here.

#pragma once

#include <cstdint>

namespace sbx::notifications {

// Notification ids the game listens for. An id's bits 25 to 30 are its area
// (the listener's mask bit), bits 16 to 24 its version.
enum Id : uint32_t {
  kSystemUi = 0x00000009,             // Data 1 shown, 0 closed.
  kSignInChanged = 0x0000000A,        // Data: the signed-in users' bits.
  kStorageDevicesChanged = 0x0000000B,
  kProfileSettingChanged = 0x0000000E,
  kMuteListChanged = 0x00000011,
  kInputDevicesChanged = 0x00000012,
  kInputDeviceConfigChanged = 0x00000013,
  kOnlineConnectionChanged = 0x02000001,  // Xbox Live: XN_LIVE_CONNECTIONCHANGED
  kInviteAccepted = 0x02000002,           // Xbox Live: XN_LIVE_INVITE_ACCEPTED (data: the user)
};

// Area bits of a listener's mask.
constexpr uint64_t kSystemArea = 1;
constexpr uint64_t kOnlineArea = 2;

// Handles are kHandleBase + 4 * n: nonzero, never -1, apart from the other
// handle ranges.
constexpr uint32_t kHandleBase = 0xF4000000;

// A listener for the areas in `mask` and versions up to `max_version`. The
// first listener made with the system area gets the start-up notifications
// (the system UI shown and closed, two sign-in changes, two of each input
// device change), as the console's first one does. 0 if none can be made.
uint32_t CreateListener(uint64_t mask, uint32_t max_version);

// The oldest notification for `listener` (of id `only` if nonzero), taken from
// its queue. False if there's none or the handle isn't a listener.
bool GetNext(uint32_t listener, uint32_t only, uint32_t* id, uint32_t* data);

// Queued for every listener whose mask and version take it.
void Broadcast(uint32_t id, uint32_t data);

// For CloseHandle: true if `handle` was a listener (now closed).
bool CloseListener(uint32_t handle);

// Tests only: every listener closed, the start-up notifications not yet sent.
void ResetForTest();

}  // namespace sbx::notifications
