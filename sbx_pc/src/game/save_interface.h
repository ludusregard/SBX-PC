// The save interface's guest objects: save slots, users, save devices and the
// replay buffers.

#pragma once

#include "game/app.h"
#include "game/guest_types.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// One per controller. The save devices' update runs the handler for its state
// (SaveDevices::handlers).
struct SaveSlot {
  // +988
  enum State : uint32_t {
    kNoUser = 0,
    kNoDevice = 1,
    kFailed = 2,  // Until the failure is acknowledged.
    kReady = 3,
    kSelectingDevice = 4,
    kEnumerating = 5,
    kChecking = 6,
    kSaving = 7,
    kLoading = 8,
    kDeleting = 9,
  };
  // +960, by index.
  enum Request : uint32_t {
    kDeviceRequest = 0,
    kEnumerateRequest = 1,
    kSaveRequest = 2,
    kLoadRequest = 3,
    kDeleteRequest = 4,
    kFailureAcknowledged = 5,
  };
  // +992
  enum Failure : uint32_t {
    kNoFailure = 0,
    kDeleteFailed = 5,
  };
  static constexpr uint32_t kIoPending = 996;
  static constexpr uint32_t kIoIncomplete = 997;
  static constexpr uint32_t kDiskFull = 112;

  u32_be vtable;
  uint8_t unknown_4[4];
  uint8_t selector_overlapped[28];  // The device selector's.
  u32_be device;  // 0 for none.
  guest::be<uint64_t> free_bytes;
  uint8_t enumerate_overlapped[28];
  u32_be enumerate_handle;
  u32_be saves;       // ContentData array.
  u32_be save_flags;  // A word per save: 1 when it couldn't be opened.
  u32_be enumerate_bytes;  // The enumeration's buffer size.
  u32_be enumerate_found;  // Saves the enumeration returned.
  u32_be enumerate_step;  // 1 enumerate, 2 wait.
  uint8_t open_overlapped[28];  // The open of the save being checked.
  u32_be check_step;  // 1 set flags, 2 open, 3 wait for the open, 4 wait for the close.
  u32_be check_item;
  uint8_t content_overlapped[28];  // The content's close or delete.
  // The content data (308 bytes) handed to the delete.
  u32_be content_device;
  u32_be content_type;
  guest::u16_be content_display_name[128];
  char content_file_name[42];
  uint8_t unknown_470[2];
  uint8_t file_overlapped[20];
  u32_be file_event;   // 0 for none.
  i32_be file_handle;  // -1 for none.
  u32_be file_bytes;
  guest::u16_be display_name[128];  // UTF-16.
  char file_name[42];
  char path[130];
  u32_be data;
  u32_be data_size;
  u32_be thumbnail;
  u32_be thumbnail_size;
  u32_be operation_step;  // Save, load or delete sub-step.
  u32_be delete_failed;
  i32_be user;  // Signed-in controller, 0 to 3.
  u32_be requests[6];  // Pending requests, by Request.
  u32_be save_count;
  u32_be state;
  u32_be failure;
  uint8_t unknown_996[4];
};
GUEST_SIZE(SaveSlot, 1000);
GUEST_OFFSET(SaveSlot, device, 36);
GUEST_OFFSET(SaveSlot, free_bytes, 40);
GUEST_OFFSET(SaveSlot, saves, 80);
GUEST_OFFSET(SaveSlot, save_flags, 84);
GUEST_OFFSET(SaveSlot, enumerate_step, 96);
GUEST_OFFSET(SaveSlot, open_overlapped, 100);
GUEST_OFFSET(SaveSlot, check_step, 128);
GUEST_OFFSET(SaveSlot, content_overlapped, 136);
GUEST_OFFSET(SaveSlot, selector_overlapped, 8);
GUEST_OFFSET(SaveSlot, enumerate_overlapped, 48);
GUEST_OFFSET(SaveSlot, enumerate_handle, 76);
GUEST_OFFSET(SaveSlot, enumerate_bytes, 88);
GUEST_OFFSET(SaveSlot, content_device, 164);
GUEST_OFFSET(SaveSlot, content_file_name, 428);
GUEST_OFFSET(SaveSlot, file_overlapped, 472);
GUEST_OFFSET(SaveSlot, file_event, 492);
GUEST_OFFSET(SaveSlot, file_handle, 496);
GUEST_OFFSET(SaveSlot, file_bytes, 500);
GUEST_OFFSET(SaveSlot, display_name, 504);
GUEST_OFFSET(SaveSlot, file_name, 760);
GUEST_OFFSET(SaveSlot, path, 802);
GUEST_OFFSET(SaveSlot, data, 932);
GUEST_OFFSET(SaveSlot, operation_step, 948);
GUEST_OFFSET(SaveSlot, user, 956);
GUEST_OFFSET(SaveSlot, requests, 960);
GUEST_OFFSET(SaveSlot, save_count, 984);
GUEST_OFFSET(SaveSlot, state, 988);
GUEST_OFFSET(SaveSlot, failure, 992);

// A user's record (Users::records).
struct UserRecord {
  // Sign-in state: 0 none, 1 local, 2 online (XUserGetSigninState's).
  u32_be signed_in;
  uint8_t unknown_4[4];
  guest::be<uint64_t> id;  // The user's id (an XUID).
  char profile_name[16];
  uint8_t online;  // Signed in online.
  uint8_t unknown_33[7];
};
GUEST_SIZE(UserRecord, 40);
GUEST_OFFSET(UserRecord, id, 8);
GUEST_OFFSET(UserRecord, profile_name, 16);
GUEST_OFFSET(UserRecord, online, 32);

// A user signed in online (Users::online_users).
struct OnlineUser {
  u32_be record;  // The user's UserRecord::signed_in.
  i32_be user;
};
GUEST_SIZE(OnlineUser, 8);

// The signed-in users (256 bytes, Users::Users sub_82099FE0; vtable
// 0x82000F98: slot 1 the count, slot 2 a user's controller).
struct Users {
  static constexpr uint32_t kCountSlot = 1;
  static constexpr uint32_t kSignedInSlot = 2;

  u32_be vtable;
  uint8_t unknown_4[4];
  UserRecord records[4];
  OnlineUser online_users[4];
  i32_be controllers[4];  // The signed-in users, in order.
  u32_be count;
  u32_be online_count;
  u32_be tick_key;      // Its run-loop tick handler's key.
  u32_be listener_key;  // Its run-loop listener's key.
  u32_be interface;        // The set-up's (the framework's).
  u32_be no_listener;      // 1 when the notification listener couldn't be made.
  u32_be listener;         // Sign-in and invite notifications.
  u32_be sign_in_changed;  // Set by each sign-in change.
  u32_be invite_accepted;  // Set by an accepted invite (Xbox Live: XN_LIVE_INVITE_ACCEPTED).
  u32_be invite_user;      // The user who accepted it.
};
GUEST_SIZE(Users, 256);
GUEST_OFFSET(Users, records, 8);
GUEST_OFFSET(Users, online_users, 168);
GUEST_OFFSET(Users, controllers, 200);
GUEST_OFFSET(Users, count, 216);
GUEST_OFFSET(Users, online_count, 220);
GUEST_OFFSET(Users, listener, 240);
GUEST_OFFSET(Users, invite_user, 252);

// The app's save devices service. Its vtable slots are the save interface's
// calls.
struct SaveDevices {
  static constexpr uint32_t kVtable = 0x82002158;
  static constexpr uint32_t kBaseVtable = 0x82002108;  // The service's base.
  static constexpr uint32_t kRequestDeviceSlot = 1;
  static constexpr uint32_t kDeviceSlot = 2;
  static constexpr uint32_t kFreeBytesSlot = 3;
  static constexpr uint32_t kSaveCountSlot = 4;
  static constexpr uint32_t kSaveAtSlot = 5;
  static constexpr uint32_t kSaveFlagSlot = 6;
  static constexpr uint32_t kStateSlot = 7;
  static constexpr uint32_t kPendingSlot = 8;
  static constexpr uint32_t kFailureSlot = 11;
  static constexpr uint32_t kAcknowledgeFailureSlot = 12;
  static constexpr uint32_t kSetRootNameSlot = 14;
  static constexpr uint32_t kRequestSaveSlot = 15;
  static constexpr uint32_t kRequestLoadSlot = 16;
  static constexpr uint32_t kRequestDeleteSlot = 17;

  u32_be vtable;
  u32_be tick_key;      // Key in the run loop's tick handlers.
  u32_be listener_key;  // Key in the run loop's listeners.
  u32_be unknown_12;  // The framework: its slot 1 gives the Users.
  char root_name[28];
  u32_be slots;  // SaveSlot array, with a SlotArrayHeader before it.
  i32_be slot_count;
  u32_be selector_flags;
  u32_be listener;  // Storage device notification listener, 0 for none.
  u32_be unknown_60;
  u32_be unknown_64;
  u32_be enumerate_count;  // Saves a slot enumerates.
  u32_be owner;  // The slot checking or deleting saves, 0 for none.
  u32_be handlers[10];  // By SaveSlot::State.

  SaveSlot* Slot(uint32_t index) { return guest::Element<SaveSlot>(slots, index); }
};
GUEST_OFFSET(SaveDevices, root_name, 16);
GUEST_OFFSET(SaveDevices, slots, 44);
GUEST_OFFSET(SaveDevices, listener, 56);
GUEST_OFFSET(SaveDevices, owner, 72);
GUEST_OFFSET(SaveDevices, handlers, 76);
GUEST_SIZE(SaveDevices, 116);

// SaveDevices::SaveDevices' r4.
struct SaveDevicesSetUp {
  u32_be run_loop;
  u32_be framework;
  u32_be tick_key;
  u32_be listener_key;
};
GUEST_SIZE(SaveDevicesSetUp, 16);

// operator new[]'s header, 8 bytes before the first slot.
struct SlotArrayHeader {
  u32_be count;
  uint8_t unknown_4[4];
};
GUEST_SIZE(SlotArrayHeader, 8);

struct RunLoopEvent {
  static constexpr uint32_t kShutDown = 1;  // Probably.

  u32_be kind;
};

// RunLoop, App and Delegate are in game/app.h.

// sub_82294300's output.
struct LocalTime {
  guest::u16_be year;
  guest::u16_be month;
  guest::u16_be day_of_week;
  guest::u16_be day;
  guest::u16_be hour;
  guest::u16_be minute;
  guest::u16_be second;
  guest::u16_be millisecond;
};
GUEST_SIZE(LocalTime, 16);

// An enumerated save (XCONTENT_DATA, 308 bytes).
struct ContentData {
  u32_be device_id;
  u32_be content_type;  // 1 for saves.
  guest::u16_be display_name[128];
  char file_name[42];
  uint8_t unknown_306[2];
};
GUEST_OFFSET(ContentData, content_type, 4);
GUEST_OFFSET(ContentData, file_name, 264);
GUEST_SIZE(ContentData, 308);

// The save date is laid out as a SYSTEMTIME's first fields.
struct ReplayRecord {
  guest::u16_be year;
  guest::u16_be month;
  guest::u16_be unknown_4;
  guest::u16_be day;
  guest::u16_be hour;
  guest::u16_be minute;
  uint8_t unknown_12[4];
  u32_be time;  // Minutes (bits 16-30), seconds (10-15) and thousandths (0-9).
  u32_be mode;
  u32_be unknown_24;
  i32_be number;
  u32_be unknown_32;
};
GUEST_OFFSET(ReplayRecord, time, 16);
GUEST_OFFSET(ReplayRecord, number, 28);
GUEST_SIZE(ReplayRecord, 36);

// An entry in the replay screens' list.
struct ReplayEntry {
  char file_name[42];
  guest::u16_be display_name[128];
  uint8_t unknown_298[2];
  i32_be number;
};
GUEST_OFFSET(ReplayEntry, display_name, 42);
GUEST_OFFSET(ReplayEntry, number, 300);
GUEST_SIZE(ReplayEntry, 304);

// [0x8280F1F8]; all from VirtualAlloc.
struct SaveBuffers {
  static constexpr uint32_t kGameDataBytes = 129200;  // A save (SaveData).
  static constexpr uint32_t kReplayBytes = 1334880;

  u32_be game_data;
  u32_be replay;
  u32_be record;   // The ReplayRecord being saved.
  u32_be records;
  u32_be entries;
  i32_be count;

  ReplayRecord* Record(uint32_t index) { return guest::Element<ReplayRecord>(records, index); }
  ReplayEntry* Entry(uint32_t index) { return guest::Element<ReplayEntry>(entries, index); }
};
GUEST_SIZE(SaveBuffers, 24);

// For the options screen's load and save pages (options_load_save.cpp).
// `player` is 0 to 3.

// SaveSlots::Device (sub_8228CE78): 0 for none.
uint32_t PlayerSaveDevice(guest::Guest& g, uint32_t player);

// GameData::Find (sub_8228D138, probably): 7 found, 8 found but damaged,
// 3 not there or no device, 4 busy.
uint32_t FindGameData(guest::Guest& g, uint32_t player);

// SaveBuffers::Destroy (sub_8228CCE0)
void DestroySaveBuffers(guest::Guest& g);

// SaveDevices::SaveDevices (sub_820A6388).
void SaveDevicesConstruct(guest::Guest& g, SaveDevices* devices, const SaveDevicesSetUp* set_up,
                          uint32_t enumerate_count);
// SaveBuffers::Create (sub_8228CA98).
void SaveBuffersCreate(guest::Guest& g);
// SaveSlots::Pending (sub_8228CEB0): nonzero while the player's slot is busy.
uint32_t SaveSlotsPending(guest::Guest& g, uint32_t player);
// Users::Name (sub_8228CBB8, probably): the player's profile name into `buffer`.
void PlayerProfileName(guest::Guest& g, uint32_t player, uint32_t buffer);
// GameData::Check (sub_8228D038) and Replays::CheckRoom (sub_8228D428): kFound,
// kRoom, kNoRoom, kNoDevice, kBusy and the like.
uint32_t GameDataCheck(guest::Guest& g, uint32_t player);
uint32_t ReplaysCheckRoom(guest::Guest& g, uint32_t player);
// The replays: BuildList (sub_8228D760), Load (sub_8228D370, by the record's
// index), SaveNew (sub_8228D918), SaveAs (sub_8228D988), Delete (sub_8228D9A8,
// 0 when the number isn't listed) and SaveFlag (sub_8228DA28, probably).
uint32_t ReplaysBuildList(guest::Guest& g, bool add_empty);
uint32_t ReplaysLoad(guest::Guest& g, uint32_t index);
uint32_t ReplaysSaveNew(guest::Guest& g);
uint32_t ReplaysSaveAs(guest::Guest& g, int32_t number);
uint32_t ReplaysDelete(guest::Guest& g, int32_t number);
uint32_t ReplaysSaveFlag(guest::Guest& g, uint32_t index);
struct PlayTime;   // game/save_data.h
struct SaveStats;
struct SaveData;
// PlayTime::Add (sub_82110928): the frames since the stats' clock mark added;
// `total` gets the sum (returned). PlayTime::Update (sub_82112988).
PlayTime* PlayTimeAdd(PlayTime* total, SaveStats* stats);
void PlayTimeUpdate(SaveData* save);
void SaveInterfaceInit(guest::Guest& g, uint32_t app);  // sub_820A01A0
void SaveInterfaceClear();  // sub_820A01F0

// SaveGame's per-player calls on the player's save slot, untraced (callers
// go through hooks/autosave.h's): RequestDevice (sub_8228CD98), the device
// state (sub_8228CDD0), the failure (sub_8228CE08), AcknowledgeFailure
// (sub_8228CE40) and Read (sub_8228CFA8).
uint32_t SaveInterfaceFinish(guest::Guest& g, uint32_t player);
uint32_t SaveInterfaceDeviceState(guest::Guest& g, uint32_t player);
uint32_t SaveInterfaceStatus(guest::Guest& g, uint32_t player);
uint32_t SaveInterfacePump(guest::Guest& g, uint32_t player);
uint32_t SaveInterfaceRead(guest::Guest& g, uint32_t player);
// SaveGame::Write (sub_8228CEE8), untraced (hooks/autosave.h's SaveGameWrite
// logs it).
void SaveInterfaceWrite(guest::Guest& g);

}  // namespace game
