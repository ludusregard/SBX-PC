// The users' profile getters (Users' vtable slots 3 to 5), the save slots'
// destructors and two of the app's interface slots (--native_save_interface,
// defined in save_interface.cpp).

#include "base/settings.h"
#include "game/app.h"
#include "game/memory.h"
#include "game/save_interface.h"

SBX_SETTING_DECLARE(bool, native_save_interface);

namespace {

using game::SaveSlot;
using game::SlotArrayHeader;
using game::UserRecord;
using game::Users;
using game::app::App;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_save_interface); }

// SaveSlot's own vtable (the destructor leaves it).
constexpr uint32_t kSaveSlotVtable = 0x82002150;

// Default profile name pointer the game shows for a user who isn't signed in.
constexpr uint32_t kNoUserName = 0x825F0304;

// The record of a user's controller (unchecked, as the game reads it).
UserRecord* RecordOf(Users* users, uint32_t user) {
  const int32_t controller = *guest::Element<guest::i32_be>(AddressOf(users->controllers), user);
  return guest::Element<UserRecord>(AddressOf(users->records), uint32_t(controller));
}

void OperatorDelete(Guest& g, uint32_t address) { g.Call(sub_8258C868, address); }

}  // namespace

namespace game {

// Users::ProfileId (slot 3): the user's profile id, 0 past the users.
// Xbox Live: the user's XUID.
uint64_t UsersProfileId(Users* users, uint32_t user) {
  if (user >= users->count) {
    return 0;
  }
  return RecordOf(users, user)->id;
}

// Users::Name (slot 4): the signed-in user's profile name, else the game's
// default name (a pointer it keeps in a global).
uint32_t UsersName(Users* users, uint32_t user) {
  if (user < users->count) {
    UserRecord* record = RecordOf(users, user);
    if (record->signed_in != 0) {
      return AddressOf(record->profile_name);
    }
  }
  return *At<u32_be>(kNoUserName);
}

// Users' slot 5: the user's online byte (UserRecord::online), 0 past the users.
uint8_t UsersSlot5(Users* users, uint32_t user) {
  if (user >= users->count) {
    return 0;
  }
  const int32_t controller = *guest::Element<guest::i32_be>(AddressOf(users->controllers), user);
  return guest::Element<UserRecord>(AddressOf(users->records), uint32_t(controller))->online;
}

// SaveSlot::~SaveSlot: the save list and its flags freed.
void DestroySaveSlot(Guest& g, SaveSlot* slot) {
  slot->vtable = kSaveSlotVtable;
  if (slot->saves != 0) {
    OperatorDelete(g, slot->saves);
  }
  if (slot->save_flags != 0) {
    OperatorDelete(g, slot->save_flags);
  }
}

// SaveSlot's deleting destructor (vector form): with flag 2 the array whose
// first slot this is (its count in the header before it) is destroyed from
// the last slot down, and with flag 1 freed. Returns what was destroyed.
uint32_t DeleteSaveSlots(Guest& g, SaveSlot* slot, uint32_t flags) {
  if ((flags & 2) != 0) {
    SlotArrayHeader* header = At<SlotArrayHeader>(AddressOf(slot) - sizeof(SlotArrayHeader));
    const int32_t count = int32_t(uint32_t(header->count));
    for (int32_t i = count - 1; i >= 0; i--) {
      DestroySaveSlot(g, guest::Element<SaveSlot>(AddressOf(slot), uint32_t(i)));
    }
    if ((flags & 1) != 0) {
      g.Call(sub_8258C940, header);  // operator delete[]
    }
    return AddressOf(header);
  }
  DestroySaveSlot(g, slot);
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(slot));
  }
  return AddressOf(slot);
}

}  // namespace game

#define SBX_USERS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();           \
  if (!On()) {                   \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);            \
  (void)g;

// Users' slots 3 to 5: r3 the users, r4 the user.
extern "C" REX_FUNC(sub_82099E38) {
  SBX_USERS_FALLBACK(sub_82099E38)
  ctx.r3.u64 = game::UsersProfileId(At<Users>(ctx.r3.u32), ctx.r4.u32);
}
extern "C" REX_FUNC(sub_82099E68) {
  SBX_USERS_FALLBACK(sub_82099E68)
  ctx.r3.u64 = game::UsersName(At<Users>(ctx.r3.u32), ctx.r4.u32);
}
extern "C" REX_FUNC(sub_82099EA8) {
  SBX_USERS_FALLBACK(sub_82099EA8)
  ctx.r3.u64 = game::UsersSlot5(At<Users>(ctx.r3.u32), ctx.r4.u32);
}

// SaveSlot::~SaveSlot: r3 the slot.
extern "C" REX_FUNC(sub_820A4730) {
  SBX_USERS_FALLBACK(sub_820A4730)
  game::DestroySaveSlot(g, At<SaveSlot>(ctx.r3.u32));
}

// SaveSlot's deleting destructor: r3 the slot, r4 the flags.
extern "C" REX_FUNC(sub_820A5880) {
  SBX_USERS_FALLBACK(sub_820A5880)
  ctx.r3.u64 = game::DeleteSaveSlots(g, At<SaveSlot>(ctx.r3.u32), ctx.r4.u32);
}

// The app services' slot 6: the framework input interface's slot 6, with the
// caller's other arguments as they are (a tail call).
extern "C" REX_FUNC(sub_820949B0) {
  SBX_USERS_FALLBACK(sub_820949B0)
  g.CallVirtual(At<u32_be>(App::FromServices(ctx.r3.u32)->framework_input), 6);
}

// The app's slot 4: the app as its services interface (a null-checked cast
// to that base), 0 for no app.
extern "C" REX_FUNC(sub_820949F8) {
  SBX_USERS_FALLBACK(sub_820949F8)
  App* app = At<App>(ctx.r3.u32);
  ctx.r3.u64 = app != nullptr ? app->Services() : 0;
}

// --- Users' notifications, the online users, teardown ---

namespace {

constexpr uint32_t kUsersVtable = 0x82000F98;
constexpr uint32_t kUsersBaseVtable = 0x82000F70;

// Users::~Users (sub_82099C50): the notification listener's handle closed.
void DestroyUsers(Guest& g, Users* users) {
  guest::StackFrame frame(g.ctx, 96);
  users->vtable = kUsersVtable;
  if (users->listener != 0) {
    g.Call(sub_82292860, uint32_t(users->listener));  // CloseHandle
  }
  users->vtable = kUsersBaseVtable;
}

using game::memory::DeleteIfFlagged;

// Users' run-loop listener (sub_82099CB8): on event 1 (quit) its tick
// handler and listener come off the run loop.
void UsersOnEvent(Guest& g, Users* users, uint32_t run_loop, const u32_be* event) {
  constexpr uint32_t kRemoveListenerSlot = 3;
  constexpr uint32_t kRemoveTickHandlerSlot = 4;
  guest::StackFrame frame(g.ctx, 112);
  if (*event != 1) {
    return;
  }
  g.CallVirtual(At<void>(run_loop), kRemoveTickHandlerSlot, &users->tick_key);
  g.CallVirtual(At<void>(run_loop), kRemoveListenerSlot, &users->listener_key);
}

}  // namespace

// Users::~Users, its deleting destructor (slot 0) and its base's (vtable
// 0x82000F70): r4 the flags.
extern "C" REX_FUNC(sub_82099C50) {
  SBX_USERS_FALLBACK(sub_82099C50)
  DestroyUsers(g, At<Users>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82099F00) {
  SBX_USERS_FALLBACK(sub_82099F00)
  const uint32_t users = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  DestroyUsers(g, At<Users>(users));
  ctx.r3.u64 = DeleteIfFlagged(g, users, flags);
}

extern "C" REX_FUNC(sub_82099C08) {
  SBX_USERS_FALLBACK(sub_82099C08)
  const uint32_t users = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 96);
  At<Users>(users)->vtable = kUsersBaseVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, users, flags);
}

// Users' listener: r3 the users, r4 the run loop, r5 the event's address.
extern "C" REX_FUNC(sub_82099CB8) {
  SBX_USERS_FALLBACK(sub_82099CB8)
  UsersOnEvent(g, At<Users>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// Users::OnlineUser (slot 7): the r4th online user's index, -1 past the count.
extern "C" REX_FUNC(sub_82099ED8) {
  SBX_USERS_FALLBACK(sub_82099ED8)
  Users* users = At<Users>(ctx.r3.u32);
  const uint32_t index = ctx.r4.u32;
  if (index >= users->online_count) {
    ctx.r3.u64 = uint64_t(int64_t(-1));
    return;
  }
  ctx.r3.u64 = uint32_t(guest::Element<game::OnlineUser>(AddressOf(users->online_users), index)->user);
}

// Users::SignInChanged (slot 8), and InviteAccepted (slot 9: the user to r4's
// word).
extern "C" REX_FUNC(sub_82099CA0) {
  SBX_USERS_FALLBACK(sub_82099CA0)
  ctx.r3.u64 = At<Users>(ctx.r3.u32)->sign_in_changed;
}

extern "C" REX_FUNC(sub_82099CA8) {
  SBX_USERS_FALLBACK(sub_82099CA8)
  Users* users = At<Users>(ctx.r3.u32);
  *At<u32_be>(ctx.r4.u32) = users->invite_user;
  ctx.r3.u64 = users->invite_accepted;
}
