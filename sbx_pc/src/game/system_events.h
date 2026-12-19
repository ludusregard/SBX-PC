// The game's readers of the system notifications: the users' sign-in watch,
// the save devices' storage watch, the network's update with its system UI
// step (the sign-in prompt and its message box), the invite watch and the
// profile settings' read (--native_system, defined in system_library.cpp).

#pragma once

#include "game/guest_types.h"
#include "game/save_interface.h"
#include "game/system_library.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// One of the system's profile settings (an XUSER_PROFILE_SETTING).
struct ProfileSetting {
  u32_be source;  // 0: the setting's default (nothing read).
  u32_be user;
  guest::be<uint64_t> user_id;
  u32_be id;
  uint8_t unknown_20[4];
  uint8_t type;
  uint8_t unknown_25[7];
  u32_be value;  // A number, or a binary's size.
  u32_be data;   // A binary's buffer.
};
GUEST_SIZE(ProfileSetting, 40);
GUEST_OFFSET(ProfileSetting, id, 16);
GUEST_OFFSET(ProfileSetting, type, 24);
GUEST_OFFSET(ProfileSetting, value, 32);

// The read's results (an XUSER_READ_PROFILE_SETTING_RESULT).
struct ProfileSettingsRead {
  u32_be count;
  u32_be settings;  // ProfileSetting array.
};
GUEST_SIZE(ProfileSettingsRead, 8);

// The sign-in and system UI state, at 0x826B73F8 (writable).
struct SignInState {
  static constexpr uint32_t kAddress = 0x826B73F8;

  // Bits of `events`: what the last update saw.
  static constexpr uint32_t kSignInChanged = 1;
  static constexpr uint32_t kSystemUiChanged = 2;
  static constexpr uint32_t kConnectionChanged = 4;
  static constexpr uint32_t kProfileChanged = 8;

  u32_be read_profile;        // Read the profile settings again.
  u32_be profile_read;        // Set after each read.
  u32_be privileges_changed;  // An online user's voice privilege changed.
  u32_be fewest_users;
  u32_be online_only;         // Count only users signed in online.
  u32_be listener;
  u32_be users_counted;
  u32_be signed_in;  // A bit per counted user.
  u32_be user_count;
  u32_be online;     // A bit per user signed in online.
  u32_be system_ui_shown;
  u32_be prompt_sign_in;
  u32_be message_box_open;
  u32_be check_count;  // Check the count once the system UI closes.
  OverlappedRecord message_box_request;
  u32_be message_box_answer;
  uint8_t unknown_88[4];
  u32_be events;
  u32_be started;     // The app has started (its first sign-in count is done).
  u32_be app_source;  // Slot 2 gives the object whose slot 8 tells it's started.
};
GUEST_SIZE(SignInState, 104);
GUEST_OFFSET(SignInState, listener, 20);
GUEST_OFFSET(SignInState, system_ui_shown, 40);
GUEST_OFFSET(SignInState, message_box_request, 56);
GUEST_OFFSET(SignInState, message_box_answer, 84);
GUEST_OFFSET(SignInState, events, 92);
GUEST_OFFSET(SignInState, app_source, 100);

// The rest of it, at 0x82608ADC (writable).
struct SignInLimits {
  static constexpr uint32_t kAddress = 0x82608ADC;

  u32_be most_users;
  u32_be sign_in_panes;  // XShowSigninUI's.
  i32_be first_user;     // The first counted user, -1 for none.
  u32_be message_box_buttons[2];  // UTF-16 texts.
};
GUEST_SIZE(SignInLimits, 20);

// The network's players (0x826B7130, 384 bytes).
struct NetPlayers {
  static constexpr uint32_t kAddress = 0x826B7130;

  uint8_t machine_id[8];
  u32_be address;  // A linked console's network address (0: this console).
  uint8_t count;
  uint8_t unknown_13;
  guest::u16_be names[4][16];  // UTF-16 profile names, by signed-in slot.
  guest::be<uint64_t> user_ids[4];
  u32_be talk_privileges[4];  // By online user, in order.
  guest::be<double> skill_mu[4];     // Each user's skill (the stats' mu and sigma).
  guest::be<double> skill_sigma[4];
  u32_be outcomes[4];  // Each user's race outcome, for the stats.
  u32_be last_heard;  // Tick of the last message from a linked console.
  u32_be user_ticks[4];  // Per user, a tick (5 s before the console joined).
  u32_be is_private;  // Its users take private slots.
  u32_be present;     // Seen in the session's list (Network::MarkPresent).
  u32_be user_indexes[4];  // The local console's users, by slot.
  u32_be regions[4];  // Profile regions, by signed-in slot.
  u32_be unknown_332[4];  // Per user, sent with the join.
  u32_be unknown_348[4];
  u32_be unknown_364[4];
  uint8_t unknown_380[4];
};
GUEST_SIZE(NetPlayers, 384);
GUEST_OFFSET(NetPlayers, names, 14);
GUEST_OFFSET(NetPlayers, user_ids, 144);
GUEST_OFFSET(NetPlayers, talk_privileges, 176);
GUEST_OFFSET(NetPlayers, last_heard, 272);
GUEST_OFFSET(NetPlayers, present, 296);
GUEST_OFFSET(NetPlayers, regions, 316);

namespace system_events {

// Users::PollNotifications (sub_82099F50): one notification a call.
void UsersPoll(guest::Guest& g, Users* users);
// Users::Refresh (sub_82099D28): each user's sign-in state, name and id.
void UsersRefresh(guest::Guest& g, Users* users);
// SaveDevices::Update (sub_820A4838)
void SaveDevicesUpdate(guest::Guest& g, SaveDevices* devices);
// SaveSlot::CheckDevice (sub_820A47E8): the device, cleared if it's gone.
uint32_t CheckDevice(guest::Guest& g, SaveSlot* slot);
// Invites::Poll (sub_821478D0): true once an invite has been accepted.
bool InvitesPoll(guest::Guest& g);
// Profile::ReadSettings (sub_821479C8): the 26 settings, read for `user`.
void ReadProfileSettings(guest::Guest& g, uint32_t user);
// SystemUi::Update (sub_8214D900)
void SystemUiUpdate(guest::Guest& g);
// Network::Update (sub_8214C8D0)
void NetworkUpdate(guest::Guest& g);

}  // namespace system_events
}  // namespace game
