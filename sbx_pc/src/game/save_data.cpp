// Native save data defaults: resets, defaults, save
// slot create/delete, menu list set-up and the boot objects' teardown.
//
// The originals memset and then store every field's default; here only the
// nonzero fields are set after the clear, which leaves the same memory.
// SaveData::NewGame (sub_82113FB0) is reached through unlock_cut_cars'
// override. sub_82105E20, the heap and VirtualAlloc stay recompiled.

#include "base/settings.h"
#include "game/data_tables.h"
#include "game/memory.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/replay_snapshots.h"
#include "game/save_data.h"
#include "game/sound_cues.h"
#include "hooks/unlock_cut_cars.h"
#include "renderer/buffers.h"

#include <cstring>


namespace {
using game::PlayersResetControllers;
using game::SaveDataDelete;

using game::ControlMap;
using game::CourseKey;
using game::CourseRecords;
using game::MenuList;
using game::SaveData;
using game::SaveGarage;
using game::SaveEntry;
using game::SaveListIndex;
using game::SaveOptions;
using game::SaveStats;
using game::StatPair;
using game::StatRecord;
using game::TwoPlayerSave;
using guest::At;
using guest::Guest;
using guest::u32_be;


// Writable game data.
constexpr uint32_t kSaves = 0x826B5838;
constexpr uint32_t kControllers = 0x826AA884;
constexpr uint32_t kControllersSet = 0x826B73F8;
constexpr uint32_t kTitleMenuList = 0x8280DE40;
constexpr uint32_t kTitleState = 0x8280DE44;
constexpr uint32_t kPlayerFlags = 0x826AA820;
constexpr uint32_t kPlayClock = 0x826B5870;  // Frames played.

// The defaults' tables (writable), returned by the getters and copied by NewGame.
constexpr uint32_t kNewGameTable60 = 0x826B4D88;
constexpr uint32_t kUnlockedTable = 0x826B2D24;
constexpr uint32_t kLeftOutTable = 0x826B3B14;
constexpr uint32_t kNewGameTableA = 0x826B3904;
constexpr uint32_t kNewGameTableB = 0x826B4DC4;

constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;

constexpr uint32_t kDefaultButtons[15] = {18, 14, 13, 9, 8, 10, 16, 15, 24, 7, 17, 0, 25, 12, 11};

// The title screen's state, as far as ResetPlayer uses it.
struct TitleState {
  uint8_t unknown_0[36];
  u32_be unknown_36;
};

template <typename T>
void Clear(T& object) {
  std::memset(&object, 0, sizeof(T));
}

u32_be& SaveSlot(uint32_t slot) { return *guest::Element<u32_be>(kSaves, slot); }

// StatRecords::Reset (sub_82113828)
void ResetStatRecords(game::StatRecords& records) {
  for (StatRecord& record : records.records) {
    for (u32_be& word : record.unknown_0) {
      word = 0;
    }
    record.unknown_12 = 0.0f;
    record.unknown_16[0] = 0;
    record.unknown_16[1] = 0;
    for (auto& index : record.unknown_24) {
      index = -1;
    }
    record.unknown_36[0] = 0;
    record.unknown_36[1] = 0;
  }
  records.unknown_720 = 0;
}

// Stats::Reset (sub_82113880)
void ResetStats(SaveStats& stats) {
  Clear(stats);
  ResetStatRecords(stats.records);
  stats.unknown_5956 = 1;
  stats.unknown_6008 = 3;
}

// Stats::Stats (sub_82105830)
void ConstructStats(SaveStats& stats) {
  stats.unknown_4888[1] = 0.0f;
  stats.unknown_4896 = 0;
  for (StatRecord& record : stats.records.records) {
    record.unknown_12 = 0.0f;
    record.unknown_16[0] = 0;
  }
  for (StatPair& pair : stats.pairs_5880) {
    pair.unknown_0 = 0.0f;
    pair.unknown_4 = 0;
  }
}

// All nodes free, as FixedList::Reset leaves them.
void ResetListIndex(SaveListIndex& list) {
  for (int i = 0; i < 50; i++) {
    list.nodes[i].slot = int16_t(i);
    list.nodes[i].next = int16_t(i + 1);
  }
  list.nodes[49].next = -1;
  list.free_head = 0;
  list.unknown_free = -1;
  list.head = -1;
  list.unknown_head = -1;
  list.count = 0;
}

}  // namespace

// Progress::Clear (sub_82113D28): clears the save up to its course records.
void game::ClearProgress(SaveData& save) {
  std::memset(&save, 0, offsetof(SaveData, course_records));
  for (SaveEntry* entries : {save.entries_12, save.entries_32}) {
    for (int i = 0; i < 2; i++) {
      entries[i].unknown_0 = 6;
      entries[i].unknown_6 = 1;
    }
  }
  ResetStats(save.stats);
  save.unknown_6108 = 14;
  save.unknown_6112 = 48;
  save.unknown_6116 = 3000;
  ResetListIndex(save.garage.list);
  save.garage.unknown_98412 = 50;
  save.unknown_109652 = 4;
  save.unknown_119900 = -1;
}

namespace {

// Options::SetDefaults (sub_82105AB8)
void SetDefaultOptions(SaveOptions& options) {
  for (u32_be& word : options.unknown_0) {
    word = 1;
  }
  options.camera_view = 2;
  options.music_volume = 15;
  options.effects_volume = 15;
  options.unknown_32 = 0;
  for (uint8_t& byte : options.unknown_36) {
    byte = 0;
  }
  for (ControlMap& map : options.maps) {
    for (int i = 0; i < 15; i++) {
      map.buttons[i] = kDefaultButtons[i];
    }
  }
}

}  // namespace

// MenuList::Init (sub_82209868): reallocates the enabled flags, a word per entry.
void game::InitMenuList(Guest& g, MenuList* list, uint32_t count, uint32_t shown, uint32_t wraps,
                        const uint32_t (&actions)[6]) {
  list->count = count;
  list->unknown_4[0] = 0;
  list->unknown_4[1] = 0;
  list->selection = 0;
  list->previous_selection = 0;
  list->shown = int32_t(count) < int32_t(shown) ? count : shown;
  const uint32_t old = list->enabled;
  for (int i = 0; i < 6; i++) {
    list->unknown_36[i] = actions[i];
  }
  list->unknown_64 = wraps;
  list->unknown_24[0] = 0;
  list->unknown_24[1] = 0;
  if (old != 0) {
    game::memory::FreeVirtual(g, old, 0u, kMemRelease);  // VirtualFree
  }
  list->enabled = game::memory::AllocateVirtual(g, 0u, uint32_t(list->count) << 2, kMemCommit,
                         kPageReadWrite);  // VirtualAlloc
  for (int32_t i = 0; i < int32_t(uint32_t(list->count)); i++) {
    *guest::Element<u32_be>(list->enabled, uint32_t(i)) = 1;
  }
}

namespace {

// CourseRecords::Reset (sub_82105E98)
void ResetCourseRecords(Guest& g, CourseRecords& records) {
  for (u32_be& word : records.unknown_0) {
    word = 0;
  }
  records.unknown_16[1] = 0;
  records.unknown_16[0] = 0;
  for (auto& record : records.records) {
    game::race_setup::ResetCourse(g, reinterpret_cast<game::CourseRecord*>(record));
  }
}


// `address` can be 0: the originals go on after a failed allocation.
template <typename T>
T& SaveMember(uint32_t address, size_t offset) {
  return *At<T>(address + uint32_t(offset));
}

}  // namespace

// SaveData::CreateTwoPlayerBlock (sub_821058B0)
void game::CreateTwoPlayerBlock(Guest& g) {
  const uint32_t address =
      game::memory::OperatorNew(g, uint32_t(sizeof(TwoPlayerSave)));  // operator new
  if (address != 0) {
    for (auto& player : At<TwoPlayerSave>(address)->players) {
      ConstructStats(At<SaveData>(guest::AddressOf(player))->stats);
    }
  }
  SaveSlot(1) = address;
  hooks::CutCars_NewGame(g, At<SaveData>(address));
  hooks::CutCars_NewGame(g, At<SaveData>(SaveSlot(1) + TwoPlayerSave::kPlayerBytes));
  SetDefaultOptions(SaveMember<SaveOptions>(SaveSlot(1), offsetof(TwoPlayerSave, options)));
}

namespace {

// BitSet400::SetAll (sub_821134F8)
void SetAllBits400(u32_be* words) {
  for (int i = 0; i < 12; i++) {
    words[i] = 0xFFFFFFFFu;
  }
  words[12] = 0x0000FFFFu;
}

}  // namespace

// SaveData::Create (sub_82105938)
void game::CreateSave(Guest& g, uint32_t slot) {
  const uint32_t address = memory::OperatorNew(g, SaveData::kBytes);  // operator new
  if (address != 0) {
    ConstructStats(At<SaveData>(address)->stats);
  }
  SaveSlot(slot) = address;
  ResetCourseRecords(g, SaveMember<CourseRecords>(address, offsetof(SaveData, course_records)));
  hooks::CutCars_NewGame(g, At<SaveData>(SaveSlot(slot)));
  SetDefaultOptions(SaveMember<SaveOptions>(SaveSlot(slot), offsetof(SaveData, options)));
  SoundBankHolderConstruct(
      At<SoundBankHolder>(SaveSlot(slot) + uint32_t(offsetof(SaveData, unknown_128904))));
}

namespace {

constexpr uint32_t kRaceDataHolder = 0x826B580C;  // Holds the race data's address.

// RaceData::Destroy: frees its block.
void DestroyRaceData(Guest& g) {
  game::memory::OperatorDeleteArray(g, *At<u32_be>(kRaceDataHolder));  // operator delete[]
}

// DataTables::Destroy: the tables' block, then the object.
void DestroyDataTables(Guest& g) {
  const game::DataTables* tables = At<game::DataTables>(*At<u32_be>(game::kDataTables));
  game::memory::OperatorDeleteArray(g, tables->block);              // operator delete[]
  game::memory::OperatorDelete(g, *At<u32_be>(game::kDataTables));  // operator delete
}

}  // namespace

// SaveData::Teardown (sub_821057F8, probably)
void game::TearDownBootObjects(Guest& g) {
  game::InputRecordingsDestroy(g);  // input recordings
  game::ReplayDestroy(g);  // replay
  DestroyRaceData(g);
  SaveDataDelete(g, 0);
  DestroyDataTables(g);
}

#define SBX_SAVE_DATA_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

namespace game {

// SaveData::Delete (sub_82105748)
void SaveDataDelete(Guest& g, uint32_t slot) {
  memory::OperatorDelete(g, SaveSlot(slot));  // operator delete
  SaveSlot(slot) = 0;
}

// Players::PlayersResetControllers (sub_8209F718)
void PlayersResetControllers() {
  for (uint32_t i = 0; i < 4; i++) {
    *guest::Element<u32_be>(kControllers, i) = i;
  }
  *At<u32_be>(kControllersSet) = 1;
}

}  // namespace game

extern "C" GUEST_FUNC(sub_82105830) {
  SBX_SAVE_DATA_FALLBACK(sub_82105830)
  ConstructStats(*At<SaveStats>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82113828) {
  SBX_SAVE_DATA_FALLBACK(sub_82113828)
  ResetStatRecords(*At<game::StatRecords>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82113880) {
  SBX_SAVE_DATA_FALLBACK(sub_82113880)
  ResetStats(*At<SaveStats>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82113D28) {
  SBX_SAVE_DATA_FALLBACK(sub_82113D28)
  game::ClearProgress(*At<SaveData>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821134F8) {
  SBX_SAVE_DATA_FALLBACK(sub_821134F8)
  SetAllBits400(At<u32_be>(ctx.r3.u32));
}

// ControlMap::SetDefault.
extern "C" GUEST_FUNC(sub_82105A18) {
  SBX_SAVE_DATA_FALLBACK(sub_82105A18)
  ControlMap* map = At<ControlMap>(ctx.r3.u32);
  for (int i = 0; i < 15; i++) {
    map->buttons[i] = kDefaultButtons[i];
  }
}

extern "C" GUEST_FUNC(sub_82105AB8) {
  SBX_SAVE_DATA_FALLBACK(sub_82105AB8)
  SetDefaultOptions(*At<SaveOptions>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82105E98) {
  SBX_SAVE_DATA_FALLBACK(sub_82105E98)
  ResetCourseRecords(g, *At<CourseRecords>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82105748) {
  SBX_SAVE_DATA_FALLBACK(sub_82105748)
  SaveDataDelete(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82105938) {
  SBX_SAVE_DATA_FALLBACK(sub_82105938)
  game::CreateSave(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_821058B0) {
  SBX_SAVE_DATA_FALLBACK(sub_821058B0)
  game::CreateTwoPlayerBlock(g);
}

// SaveData::TwoPlayerBlock
uint32_t game::TwoPlayerBlock() { return SaveSlot(1); }

extern "C" GUEST_FUNC(sub_821057E8) {
  SBX_SAVE_DATA_FALLBACK(sub_821057E8)
  ctx.r3.u64 = game::TwoPlayerBlock();
}

// CourseRecords::Of: two records per course, by traffic; the key isn't checked.
extern "C" GUEST_FUNC(sub_82105D88) {
  SBX_SAVE_DATA_FALLBACK(sub_82105D88)
  CourseRecords* records = At<CourseRecords>(ctx.r3.u32);
  const CourseKey* key = At<CourseKey>(ctx.r4.u32);
  const uint32_t index = uint32_t(key->course) * 2 + uint32_t(key->traffic);
  ctx.r3.u64 = uint32_t(guest::AddressOf(records->records) + sizeof(records->records[0]) * index);
}

extern "C" GUEST_FUNC(sub_821057F8) {
  SBX_SAVE_DATA_FALLBACK(sub_821057F8)
  game::TearDownBootObjects(g);
}

extern "C" GUEST_FUNC(sub_8209F718) {
  SBX_SAVE_DATA_FALLBACK(sub_8209F718)
  PlayersResetControllers();
}

// MenuList::Init: r3 the list, r4 its count, r5 the most shown, r6 into
// +64, r7 to r10 and the two words at the caller's r1 + 84 and + 92 into
// +36 to +56.
extern "C" GUEST_FUNC(sub_82209868) {
  SBX_SAVE_DATA_FALLBACK(sub_82209868)
  struct StackArguments {
    uint8_t linkage[84];
    u32_be ninth;
    uint8_t unknown_88[4];
    u32_be tenth;
  };
  const StackArguments* stack = At<StackArguments>(ctx.r1.u32);
  const uint32_t words[6] = {ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32, stack->ninth,
                             stack->tenth};
  game::InitMenuList(g, At<MenuList>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, words);
}

// TitleScreen::ResetPlayer
void game::ResetTitlePlayer(Guest& g) {
  constexpr uint32_t kTitleWords[6] = {154, 153, 155, 156, 159, 158};
  InitMenuList(g, At<MenuList>(*At<u32_be>(kTitleMenuList)), 1, 1, 0, kTitleWords);
  At<TitleState>(*At<u32_be>(kTitleState))->unknown_36 = 0;
  for (uint32_t i = 0; i < 4; i++) {
    *guest::Element<u32_be>(kPlayerFlags, i) = 1;
  }
  SaveDataDelete(g, 0);
  CreateSave(g, 0);
  PlayersResetControllers();
}

extern "C" GUEST_FUNC(sub_8221F7A8) {
  SBX_SAVE_DATA_FALLBACK(sub_8221F7A8)
  game::ResetTitlePlayer(g);
}

// The defaults' tables' getters.
extern "C" GUEST_FUNC(sub_820CCA60) {
  SBX_SAVE_DATA_FALLBACK(sub_820CCA60)
  ctx.r3.u64 = kNewGameTable60;
}

extern "C" GUEST_FUNC(sub_820CCA70) {
  SBX_SAVE_DATA_FALLBACK(sub_820CCA70)
  ctx.r3.u64 = kUnlockedTable;
}

extern "C" GUEST_FUNC(sub_820CCA80) {
  SBX_SAVE_DATA_FALLBACK(sub_820CCA80)
  ctx.r3.u64 = kLeftOutTable;
}

extern "C" GUEST_FUNC(sub_820CCA90) {
  SBX_SAVE_DATA_FALLBACK(sub_820CCA90)
  ctx.r3.u64 = kNewGameTableA;
}

extern "C" GUEST_FUNC(sub_820CCAA0) {
  SBX_SAVE_DATA_FALLBACK(sub_820CCAA0)
  ctx.r3.u64 = kNewGameTableB;
}

// SaveData::NewGame (sub_82113FB0). The unlocks are worked out in the
// original's 176-byte frame at +80, which memcpy is handed. Called from
// unlock_cut_cars' override, which sets the cut cars' bits after it.
void game::SaveDataNewGame(Guest& g, SaveData* save) {
  struct NewGameFrame {
    uint8_t linkage[80];
    u32_be unlocked[15];
  };
  guest::StackFrame frame(g.ctx, 176);
  u32_be* unlocked = At<NewGameFrame>(frame.Local(0))->unlocked;

  ClearProgress(*save);
  save->unknown_0 = 1;
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104552), kNewGameTable60, 60u);  // memcpy
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104672), kNewGameTableA, 28u);
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104700), kNewGameTableB, 28u);
  save->unknown_104728 = 0x703;
  save->unknown_104740 = 0;
  save->unknown_104736 = 0xCF0F;

  renderer::Memcpy(g, guest::AddressOf(unlocked), kUnlockedTable, 60u);
  const u32_be* left_out = At<u32_be>(kLeftOutTable);
  for (int i = 0; i < 15; i++) {
    unlocked[i] = unlocked[i] & ~uint32_t(left_out[i]);
  }
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104612), guest::AddressOf(unlocked), 60u);
  save->car_unlocks = save->car_unlocks | 0x6BFDF3u;

  SetAllBits400(save->bits_109596);
  for (uint32_t bit = 310; bit <= 375; bit++) {
    save->bits_109596[bit >> 5] &= ~(1u << (bit & 31));
  }
  save->stats.play_clock_mark = *At<u32_be>(kPlayClock);
}

// SaveData::NewGameKeepCars (sub_82114278): a new game that keeps the garage,
// the money and the car unlocks, and sets bits 0 to 3 of +109648. The kept
// blocks are copied out to the original's 98,720-byte frame and back.
// Called from unlock_cut_cars' override, which sets the cut cars' bits after it.
void game::SaveDataNewGameKeepCars(Guest& g, SaveData* save) {
  constexpr uint32_t kGarageBytes = offsetof(SaveGarage, unknown_98412);  // The list and cars.
  struct KeepCarsFrame {
    uint8_t linkage[80];
    uint8_t kept_104700[28];
    uint8_t unknown_108[4];
    uint8_t kept_104672[28];
    uint8_t unknown_140[4];
    uint8_t kept_104552[60];
    uint8_t unknown_204[4];
    uint8_t garage[kGarageBytes];
  };
  static_assert(offsetof(KeepCarsFrame, kept_104672) == 112);
  static_assert(offsetof(KeepCarsFrame, kept_104552) == 144);
  static_assert(offsetof(KeepCarsFrame, garage) == 208);
  guest::StackFrame frame(g.ctx, 98720);
  KeepCarsFrame* kept = At<KeepCarsFrame>(frame.Local(0));
  renderer::Memcpy(g, guest::AddressOf(kept->garage), guest::AddressOf(&save->garage),
                   kGarageBytes);  // memcpy
  renderer::Memcpy(g, guest::AddressOf(kept->kept_104552), guest::AddressOf(save->unknown_104552),
                   60u);
  renderer::Memcpy(g, guest::AddressOf(kept->kept_104672), guest::AddressOf(save->unknown_104672),
                   28u);
  renderer::Memcpy(g, guest::AddressOf(kept->kept_104700), guest::AddressOf(save->unknown_104700),
                   28u);
  const uint32_t money = save->unknown_6116;
  const uint32_t unlocks[3] = {save->car_unlocks, save->more_car_unlocks[0],
                               save->more_car_unlocks[1]};

  ClearProgress(*save);
  hooks::CutCars_NewGame(g, save);
  save->unknown_4 = 1;

  renderer::Memcpy(g, guest::AddressOf(&save->garage), guest::AddressOf(kept->garage),
                   kGarageBytes);
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104552), guest::AddressOf(kept->kept_104552),
                   60u);
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104672), guest::AddressOf(kept->kept_104672),
                   28u);
  renderer::Memcpy(g, guest::AddressOf(save->unknown_104700), guest::AddressOf(kept->kept_104700),
                   28u);
  save->unknown_6116 = money;
  save->car_unlocks = unlocks[0];
  save->more_car_unlocks[0] = unlocks[1];
  save->more_car_unlocks[1] = unlocks[2];
  save->bits_109648 = save->bits_109648 | 0xFu;
}

// RaceData::Destroy, DataTables::Destroy
extern "C" GUEST_FUNC(sub_820FFA58) {
  SBX_SAVE_DATA_FALLBACK(sub_820FFA58)
  DestroyRaceData(g);
}

extern "C" GUEST_FUNC(sub_82117118) {
  SBX_SAVE_DATA_FALLBACK(sub_82117118)
  DestroyDataTables(g);
}
