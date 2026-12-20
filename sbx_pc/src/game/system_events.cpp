// The game's readers of the system notifications (see system_events.h). The
// notifications come from SBX's own queue (src/system/notifications.h);
// the voice engine's steps and the network's other calls stay recompiled.

#include "game/system_events.h"

#include "base/settings.h"
#include "game/files.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/network.h"
#include "game/threads.h"
#include "game/xapi.h"
#include "online/sessions.h"
#include "online/sockets.h"
#include "system/notifications.h"

#include <cstring>


namespace game::system_events {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;
using sbx::notifications::Id;

constexpr uint32_t kUsersCount = 4;
constexpr uint32_t kSaveSlotStates = 5;  // SaveDevices' slot 7 below this: a slot to clear.
constexpr uint32_t kMuteListChanged = 17;  // Network's other notification.

// The invite watch (writable).
constexpr uint32_t kInviteListener = 0x826B6580;
constexpr uint32_t kNetListener = 0x826B6584;      // Network's (mute list changes).
constexpr uint32_t kInviteUser = 0x826B6DB4;
constexpr uint32_t kInvitePending = 0x826B6DB8;
constexpr uint32_t kNetHost = 0x826B6DBC;          // Network::Init's object.
constexpr uint32_t kInviteTaken = 0x826B6DC0;
constexpr uint32_t kInviteJoin = 0x8280F120;       // Join the accepted invite's session.
// The network host's slot 2: an object whose slot 9 takes an invite from the
// session layer (into the user word given), true if there was one.
constexpr uint32_t kNetSessionsSlot = 2;
constexpr uint32_t kTakeInviteSlot = 9;

// The profile settings (writable).
constexpr uint32_t kProfileRequest = 0x826B5D58;   // The read's request record.
constexpr uint32_t kProfileReadSize = 0x826B6598;
constexpr uint32_t kProfileRead = 0x826B659C;      // ProfileSettingsRead, 0 before the first.
constexpr uint32_t kProfileBuffers = 0x826B6160;   // 26 ProfileSettings with buffers.
constexpr uint32_t kProfileSettingIds = 0x82008DE0;  // Read-only: the 26 ids.
constexpr uint32_t kProfileSettingCount = 26;
constexpr uint32_t kFirstLongSetting = 23;  // From here buffers of 1000 bytes, before 512.
constexpr uint32_t kRegionSetting = 3;
constexpr uint32_t kLocalRegion = 0x826B6D50;

constexpr uint32_t kPlayerUsers = 0x826AA884;  // Player 0's user.
constexpr uint32_t kVoice = 0x826B6F60;        // The voice engine's holder.
constexpr uint32_t kVoiceStatus = 0x826B72E0;  // Network's voice status.
constexpr uint32_t kNetState = 0x826B6574;
constexpr uint32_t kFirstNetState = 4096;
constexpr uint32_t kLastNetState = 4108;
// The voice engine's slot 13: whether a user may talk.
constexpr uint32_t kMayTalkSlot = 13;
// The app source's slot 2, and that object's slot 8: started.
constexpr uint32_t kAppSlot = 2;
constexpr uint32_t kStartedSlot = 8;

// The sign-in message box (read-only texts) and XLaunchNewImage's name (an
// empty string: the dashboard).
constexpr uint32_t kSignInErrorTitle = 0x82009144;
constexpr uint32_t kSignInErrorText = 0x82009158;
constexpr uint32_t kDashboard = 0x820021B0;
constexpr uint32_t kAnyUser = 255;
constexpr uint32_t kMessageBoxButtons = 2;
constexpr uint32_t kWarningIcon = 1;
constexpr uint32_t kSignInPanesOnline = 2;

SignInState& State() { return *At<SignInState>(SignInState::kAddress); }
SignInLimits& Limits() { return *At<SignInLimits>(SignInLimits::kAddress); }
u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

bool CountInRange(uint32_t count) {
  return count >= State().fewest_users && count <= Limits().most_users;
}

// Players::SignedInSlot (sub_8209F750)
int32_t SignedInSlot(Guest& g, uint32_t player) {
  return game::PlayersSignedInSlot(player);
}

// XUserGetSigninState (sub_82292A68, the online layer's)
uint32_t SignInStateOf(Guest& g, uint32_t user) { return sbx::online::UserSigninState(g, user); }

// The users' sign-in count after a sign-in change.
void CountUsers(Guest& g) {
  SignInState& state = State();
  state.user_count = 0;
  state.signed_in = 0;
  state.online = 0;
  Limits().first_user = -1;
  for (uint32_t user = 0; user < kUsersCount; user++) {
    const uint32_t signed_in = SignInStateOf(g, user);
    if (signed_in == 0) {
      continue;
    }
    const uint32_t online = signed_in == 2 ? 1 : 0;
    state.online |= online << user;
    if (state.online_only != 0 && online == 0) {
      continue;
    }
    state.signed_in |= 1u << user;
    if (Limits().first_user == -1) {
      Limits().first_user = int32_t(user);
    }
    state.user_count += 1;
  }
  state.users_counted = 1;
  state.prompt_sign_in = CountInRange(state.user_count) ? 0 : 1;
  state.check_count = 1;
}

// The message box asking to sign in again or quit, while the count is wrong
// (XShowMessageBoxUI, sub_82292D28). The original first copies its text to
// its frame with swprintf (sub_822942B8); the text has no format codes and
// only the message box reads it, so the read-only text is passed as it is.
void AskAboutSignIn(Guest& g) {
  SignInState& state = State();
  std::memset(&state.message_box_request, 0, sizeof(OverlappedRecord));
  system_library::ShowMessageBox(g, kAnyUser, kSignInErrorTitle, kSignInErrorText,
                                 kMessageBoxButtons, AddressOf(Limits().message_box_buttons), 0,
                                 kWarningIcon, &state.message_box_answer,
                                 &state.message_box_request);
  state.message_box_open = 1;
}

// The message box's answer, once it's in: 0 sign in again, 1 quit.
void TakeAnswer(Guest& g) {
  SignInState& state = State();
  if (state.message_box_request.result == OverlappedRecord::kPending) {
    return;
  }
  state.message_box_open = 0;
  // XGetOverlappedResult (sub_822936E0)
  if (threads::GetSystemOverlappedResult(g, &state.message_box_request, 0u, 1u) != 0) {
    return;
  }
  const uint32_t answer = state.message_box_answer;
  if (answer > 1) {
    return;
  }
  if (answer == 1) {
    system_library::LaunchNewImage(kDashboard, 0);  // XLaunchNewImage (sub_82294228)
  }
  state.prompt_sign_in = 1;
  state.check_count = 0;
}

// The sign-in screen (XShowSigninUI, sub_82292D00), once nothing else of the
// system's is shown.
void PromptSignIn(uint32_t system_ui_shown) {
  SignInState& state = State();
  if (state.prompt_sign_in == 0 || system_ui_shown != 0 || state.users_counted == 0) {
    return;
  }
  const uint32_t flags = state.online_only != 0 ? kSignInPanesOnline : 0;
  state.prompt_sign_in = 0;
  if (system_library::ShowSignIn(Limits().sign_in_panes, flags) == system_library::kSuccess) {
    state.system_ui_shown = 1;
    state.check_count = 1;
  }
}

}  // namespace

void UsersRefresh(Guest& g, Users* users) {
  users->count = 0;
  users->online_count = 0;
  for (uint32_t user = 0; user < kUsersCount; user++) {
    UserRecord& record = users->records[user];
    record.signed_in = SignInStateOf(g, user);
    if (record.signed_in == 0) {
      continue;
    }
    sbx::online::UserGetName(g, user, guest::AddressOf(record.profile_name), 16u);  // XUserGetName
    sbx::online::UserGetXuid(g, user, guest::AddressOf(&record.id));                // XUserGetXUID
    record.online = 0;
    if (record.signed_in == 2) {
      record.online = 1;
      OnlineUser& online = users->online_users[uint32_t(users->online_count)];
      online.record = AddressOf(&record.signed_in);
      online.user = int32_t(user);
      users->online_count += 1;
    }
    users->controllers[uint32_t(users->count)] = int32_t(user);
    users->count += 1;
  }
}

void UsersPoll(Guest& g, Users* users) {
  if (users->listener == 0) {
    return;
  }
  uint32_t id = 0;
  uint32_t data = 0;
  if (!system_library::NextNotification(users->listener, &id, &data)) {
    return;
  }
  if (id == Id::kSignInChanged) {
    users->sign_in_changed = 1;
    UsersRefresh(g, users);
  } else if (id == Id::kInviteAccepted) {
    users->invite_accepted = 1;
    users->invite_user = data;
  }
}

uint32_t CheckDevice(Guest& g, SaveSlot* slot) {
  StackFrame frame(g.ctx, 176);  // XContentGetDeviceData's record at +80.
  if (slot->device != 0 && files::GetContentDeviceData(
                               slot->device, At<files::StorageDeviceData>(frame.Local(80))) != 0) {
    slot->device = 0;
  }
  return slot->device;
}

void SaveDevicesUpdate(Guest& g, SaveDevices* devices) {
  if (devices->listener == 0) {
    return;
  }
  Users* users = At<Users>(g.CallVirtual(At<u32_be>(devices->unknown_12), 1));
  for (int32_t i = 0; i < devices->slot_count; i++) {
    devices->Slot(uint32_t(i))->user = int32_t(g.CallVirtual(users, Users::kSignedInSlot, i));
  }
  uint32_t id = 0;
  uint32_t data = 0;
  if (system_library::NextNotification(devices->listener, &id, &data) &&
      id == Id::kStorageDevicesChanged) {
    for (int32_t i = 0; i < int32_t(g.CallVirtual(users, Users::kCountSlot)); i++) {
      CheckDevice(g, devices->Slot(uint32_t(i)));
    }
  }
  for (int32_t i = 0; i < devices->slot_count; i++) {
    SaveSlot* slot = devices->Slot(uint32_t(i));
    if ((slot->user < 0 || slot->user > 3) &&
        g.CallVirtual(devices, SaveDevices::kStateSlot, i) < kSaveSlotStates) {
      slot->device = 0;
      slot->state = SaveSlot::kNoUser;
      slot->save_count = 0;
      for (uint32_t r = 0; r < 4; r++) {
        slot->requests[r] = 0;
      }
    }
    slot = devices->Slot(uint32_t(i));
    slot->state = g.CallAddress(devices->handlers[uint32_t(slot->state)], devices, slot);
  }
}

bool InvitesPoll(Guest& g) {
  if (Word(kInviteTaken) == 1) {
    return false;
  }
  uint32_t id = 0;
  uint32_t data = 0;
  bool got = system_library::NextNotification(Word(kInviteListener), &id, &data);
  if (got && id == Id::kInviteAccepted) {
    Word(kInviteUser) = data;
    Word(kInvitePending) = 1;
  } else if (Word(kInvitePending) == 0) {
    const uint32_t sessions = g.CallVirtual(At<u32_be>(Word(kNetHost)), kNetSessionsSlot);
    if (g.CallVirtual(At<u32_be>(sessions), kTakeInviteSlot, kInviteUser) != 0) {
      Word(kInvitePending) = 1;
      got = true;
      id = Id::kInviteAccepted;
    }
  }
  if (got && id == Id::kInviteAccepted) {
    Word(kInviteTaken) = 1;
    return true;
  }
  return false;
}

void ReadProfileSettings(Guest& g, uint32_t user) {
  std::memset(At<OverlappedRecord>(kProfileRequest), 0, sizeof(OverlappedRecord));
  ProfileSetting* buffers = At<ProfileSetting>(kProfileBuffers);
  if (Word(kProfileRead) != 0) {
    memory::OperatorDeleteArray(g, uint32_t(Word(kProfileRead)));  // free
    for (uint32_t i = 0; i < kProfileSettingCount; i++) {
      memory::OperatorDeleteArray(g, uint32_t(buffers[i].data));  // free
    }
  }
  Word(kProfileReadSize) = 0;
  // XUserReadProfileSettings (sub_8255CCB8), first for the size.
  sbx::online::UserReadProfileSettings(g, 0u, 0u, kProfileSettingCount, kProfileSettingIds,
                                       kProfileReadSize, 0u, 0u);
  Word(kProfileRead) =
      memory::OperatorNewArray(g, uint32_t(Word(kProfileReadSize)));  // operator new
  std::memset(At<uint8_t>(Word(kProfileRead)), 0, Word(kProfileReadSize));
  for (uint32_t i = 0; i < kProfileSettingCount; i++) {
    if (i >= kFirstLongSetting) {
      buffers[i].data = memory::OperatorNewArray(g, 1000u);  // operator new
      buffers[i].value = 1000;
      std::memset(At<uint8_t>(buffers[i].data), 0, 1000);
    } else {
      buffers[i].data = memory::OperatorNewArray(g, 512u);  // operator new
      buffers[i].value = 256;
    }
  }
  sbx::online::UserReadProfileSettings(g, 0u, user, kProfileSettingCount, kProfileSettingIds,
                                       kProfileReadSize, uint32_t(Word(kProfileRead)),
                                       kProfileRequest);
}

void SystemUiUpdate(Guest& g) {
  SignInState& state = State();
  uint32_t events = 0;
  if (state.message_box_open == 0 && state.system_ui_shown == 0 && state.check_count != 0 &&
      !CountInRange(state.user_count)) {
    AskAboutSignIn(g);
  }
  if (state.message_box_open != 0) {
    TakeAnswer(g);
  }
  if (state.message_box_open == 0) {
    PromptSignIn(state.system_ui_shown);
  }

  bool sign_in_changed = false;
  if (state.started == 0) {
    const uint32_t app = g.CallVirtual(At<u32_be>(state.app_source), kAppSlot);
    if (g.CallVirtual(At<u32_be>(app), kStartedSlot) != 0) {
      state.started = 1;
      sign_in_changed = true;
    }
  }
  if (!sign_in_changed) {
    uint32_t id = 0;
    uint32_t data = 0;
    if (system_library::NextNotification(state.listener, &id, &data)) {
      switch (id) {
        case Id::kSystemUi:
          events = SignInState::kSystemUiChanged;
          state.system_ui_shown = data;
          if (state.users_counted != 0) {
            state.prompt_sign_in = CountInRange(state.user_count) ? 0 : 1;
          }
          break;
        case Id::kSignInChanged:
          sign_in_changed = true;
          break;
        case Id::kProfileSettingChanged:
          events = SignInState::kProfileChanged;
          break;
        case Id::kOnlineConnectionChanged:
          events = SignInState::kConnectionChanged;
          break;
        default:
          break;
      }
    }
  }
  if (sign_in_changed) {
    events = SignInState::kSignInChanged;
    CountUsers(g);
  }
  state.events = events;
}

void NetworkUpdate(Guest& g) {
  StackFrame frame(g.ctx, 512);  // The profile name is read into it.
  if (At<OverlappedRecord>(kProfileRequest)->result == OverlappedRecord::kPending) {
    return;
  }
  SystemUiUpdate(g);
  SignInState& state = State();
  NetPlayers* players = At<NetPlayers>(NetPlayers::kAddress);
  const uint32_t events = state.events;

  // Each online user's voice privilege, in order.
  uint32_t online = 0;
  for (uint32_t user = 0; user < kUsersCount; user++) {
    if ((state.online & (1u << user)) == 0) {
      continue;
    }
    const uint32_t before = players->talk_privileges[online];
    const uint32_t may_talk = g.CallVirtual(At<u32_be>(Word(kVoice)), kMayTalkSlot, user) != 0 ? 1 : 0;
    players->talk_privileges[online] = may_talk;
    if (before != may_talk) {
      state.privileges_changed = 1;
    }
    online++;
  }

  // The local profile region, after a profile read.
  if (state.profile_read != 0) {
    state.profile_read = 0;
    if (state.user_count != 0) {
      const ProfileSettingsRead* read = At<ProfileSettingsRead>(Word(kProfileRead));
      if (read->settings == 0) {
        state.read_profile = 1;
      } else if (SignedInSlot(g, 0) >= 0) {
        const ProfileSetting& region = Element<ProfileSetting>(read->settings, kRegionSetting)[0];
        Word(kLocalRegion) = region.source == 0 ? 0u : uint32_t(region.value);
        At<ProfileSetting>(kProfileBuffers)[kRegionSetting].value = uint32_t(Word(kLocalRegion));
        const int32_t slot = SignedInSlot(g, 0);
        players->regions[uint32_t(slot)] = uint32_t(Word(kLocalRegion));
      }
    }
  }

  // The signed-in users' ids and names.
  const bool signed_in_changed = (events & SignInState::kSignInChanged) != 0;
  if (signed_in_changed) {
    players->count = 0;
    for (uint32_t user = 0; user < kUsersCount; user++) {
      std::memset(players->names[user], 0, sizeof(players->names[user]));
      if ((state.signed_in & (1u << user)) == 0) {
        continue;
      }
      const uint32_t slot = players->count;
      sbx::online::UserGetXuid(g, user, guest::AddressOf(&players->user_ids[slot]));  // XUserGetXUID
      sbx::online::UserGetName(g, user, frame.Local(96), 16u);       // XUserGetName
      *At<uint8_t>(frame.Local(111)) = 0;
      // MultiByteToWideChar (sub_82294090)
      game::xapi::MultiByteToWideChar(g, 0u, frame.Local(96), -1, AddressOf(players->names[slot]), 16u);
      players->count = uint8_t(players->count + 1);
    }
  }
  if (signed_in_changed || (events & SignInState::kProfileChanged) != 0 ||
      state.read_profile == 1) {
    uint32_t user = Word(kPlayerUsers);
    const uint32_t bit = user < 32 ? 1u << user : 0;  // The shift's result past 31.
    if ((state.signed_in & bit) == 0) {
      user = uint32_t(int32_t(Limits().first_user));
    }
    ReadProfileSettings(g, user);
    state.read_profile = 0;
    state.profile_read = 1;
  }
  if (signed_in_changed) {
    network::UpdateVoiceUsers(g, At<VoiceChat>(kVoice));  // Voice::UpdateUsers
  }
  if ((events & SignInState::kConnectionChanged) != 0) {
    // XNetGetTitleXnAddr until there's an address, then its machine id.
    while (sbx::online::XNetGetTitleXnAddr(g, frame.Local(112)) == 0) {
    }
    sbx::online::XNetXnAddrToMachineId(g, frame.Local(112), guest::AddressOf(players->machine_id));  // XNetXnAddrToMachineId
  }
  if (!CountInRange(state.user_count)) {
    return;
  }
  if (InvitesPoll(g)) {
    Word(kInviteJoin) = 1;
    return;
  }
  uint32_t id = 0;
  uint32_t data = 0;
  if (system_library::NextNotification(Word(kNetListener), &id, &data) && id == kMuteListChanged) {
    network::SendMuteList(g);
  }
  if (network::VoiceHasData(g, At<VoiceChat>(kVoice)) != 0) {  // Voice::Talking
    network::SendVoice(g);
  }
  network::PollSession(g, At<NetSession>(kVoiceStatus));
  const uint32_t net_state = Word(kNetState);
  if (net_state - kFirstNetState > kLastNetState - kFirstNetState) {
    return;
  }
  // The debug prints of the voice status (sub_821611F0, empty in the game) are
  // left out, with the text conversion that fed one (WideCharToMultiByte,
  // sub_82294168, into the frame).
  if (At<u32_be>(kVoiceStatus)[22] == 0) {
    network::Receive(g);
    network::SendKeepAlives(g);
  }
}

}  // namespace game::system_events

namespace {

using guest::At;
using guest::Guest;
namespace events = game::system_events;


}  // namespace

#define SBX_SYSTEM_EVENTS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);

// Users::PollNotifications
extern "C" GUEST_FUNC(sub_82099F50) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_82099F50)
  events::UsersPoll(g, At<game::Users>(ctx.r3.u32));
}

// Users::Refresh
extern "C" GUEST_FUNC(sub_82099D28) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_82099D28)
  events::UsersRefresh(g, At<game::Users>(ctx.r3.u32));
}

// SaveDevices::Update
extern "C" GUEST_FUNC(sub_820A4838) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_820A4838)
  events::SaveDevicesUpdate(g, At<game::SaveDevices>(ctx.r3.u32));
}

// SaveSlot::CheckDevice
extern "C" GUEST_FUNC(sub_820A47E8) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_820A47E8)
  ctx.r3.u64 = events::CheckDevice(g, At<game::SaveSlot>(ctx.r3.u32));
}

// Invites::Poll
extern "C" GUEST_FUNC(sub_821478D0) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_821478D0)
  ctx.r3.u64 = events::InvitesPoll(g) ? 1 : 0;
}

// Profile::ReadSettings
extern "C" GUEST_FUNC(sub_821479C8) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_821479C8)
  events::ReadProfileSettings(g, ctx.r3.u32);
}

// SystemUi::Update
extern "C" GUEST_FUNC(sub_8214D900) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_8214D900)
  events::SystemUiUpdate(g);
}

// Network::Update
extern "C" GUEST_FUNC(sub_8214C8D0) {
  SBX_SYSTEM_EVENTS_FALLBACK(sub_8214C8D0)
  events::NetworkUpdate(g);
}
