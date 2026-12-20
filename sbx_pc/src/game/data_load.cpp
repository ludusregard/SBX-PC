// Native boot data set-up: the boot load and unload,
// the objects it creates and their constructors, the defaults' bit sets, and
// the two UI movie lists.
//
// The constructors only set each vector's w; vectors are listed as runs of
// byte offsets since the fields are only known by offset. The heap, the
// archive, the UI movies, the data tables' load and the other boot steps
// stay recompiled.

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/car_spec.h"
#include "game/data_tables.h"
#include "game/math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/race_setup.h"
#include "game/render_services.h"
#include "game/replay_snapshots.h"
#include "game/save_data.h"
#include "game/strings.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/video_output.h"
#include "game/xapi.h"
#include "renderer/device_resources.h"

namespace {
using game::UnloadBootData;

using game::InputRecordings;
using game::Member4080;
using game::Record5232;
using game::Replay;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;


// The boot's object pointers and loaded flag.
constexpr uint32_t kRaceData = 0x826B580C;
constexpr uint32_t kInputRecordings = 0x826B582C;
constexpr uint32_t kReplay = 0x826B5830;
constexpr uint32_t kBootLoaded = 0x826B586C;

// Its movie list's count and a word before the list.
constexpr uint32_t kLoadingScreenWords[] = {0x8280EEB0, 0x8280EE68};
// Asset ids.
constexpr uint32_t kLoadingMovies[] = {0x582E, 0x582D, 0x582F};

constexpr uint32_t kLoadingScreenMovies = 0x8280EE70;
constexpr uint32_t kOtherMovies = 0x8280F618;
constexpr uint32_t kOtherMovieIds = 0x8262808C;
constexpr uint32_t kOtherMovieIdCount = 3;
constexpr uint32_t kOtherMovieWords = 0x8280F5D8;
constexpr uint32_t kOtherMovieWordCount = 9;
constexpr uint32_t kOtherMovieWord = 0x8280F608;
constexpr uint32_t kOtherMovieFlag = 0x82628088;
// Render app vtable slot 8 is the render manager; its slots 1 and 2 return
// the command list and renderer.

constexpr uint32_t kUiMovieBytes = 40976;

// The game doesn't check the count against the room.
struct MovieList {
  u32_be movies[16];
  u32_be count;

  u32_be& Movie(uint32_t index) { return *guest::Element<u32_be>(AddressOf(movies), index); }
};
GUEST_OFFSET(MovieList, count, 64);

struct GroupBits {
  u32_be words[15];
};
GUEST_SIZE(GroupBits, 60);

// Bits first to end - 1.
struct BitRange {
  uint16_t first;
  uint16_t end;
};

// The defaults' bit sets. The two A/B new game sets are 7 words, the rest
// 15.
constexpr uint32_t kUnlockedBits = 0x826B2D24;
constexpr uint32_t kNewGameBitsA = 0x826B3904;
constexpr uint32_t kNewGameBitsB = 0x826B4DC4;
constexpr uint32_t kNewGameBits = 0x826B4D88;
constexpr uint32_t kScratchBits = 0x826B3D44;
constexpr uint32_t kGroupBits = 0x826B2D60;
constexpr uint32_t kGroupCount = 48;
constexpr uint32_t kSetWords = 15;
constexpr uint32_t kSmallSetWords = 7;

// From the original's jump table on the group index; group 29 gets none.
// Groups nest: 0 is 1 and 2, 3 is 4 and 5, 12 is 13 to 15...
constexpr BitRange kGroupRanges[kGroupCount] = {
    {0, 20},    {0, 10},    {10, 20},   {20, 34},   {20, 27},   {27, 34},   {34, 41},
    {41, 48},   {48, 55},   {55, 62},   {62, 69},   {69, 76},   {76, 88},   {76, 80},
    {80, 84},   {84, 88},   {88, 95},   {95, 108},  {95, 96},   {96, 100},  {100, 104},
    {104, 108}, {108, 119}, {119, 130}, {130, 141}, {141, 152}, {152, 170}, {152, 158},
    {158, 164}, {0, 0},     {170, 174}, {174, 178}, {178, 182}, {182, 186}, {186, 189},
    {189, 389}, {389, 391}, {391, 395}, {395, 400}, {400, 404}, {404, 410}, {410, 435},
    {410, 415}, {415, 420}, {420, 425}, {425, 430}, {430, 435}, {435, 454}};

// Each group's first bit, and bits 404 to 410.
constexpr BitRange kUnlockedRanges[] = {
    {0, 1},     {10, 11},   {20, 21},   {27, 28},   {34, 35},   {41, 42},   {48, 49},
    {55, 56},   {62, 63},   {69, 70},   {76, 77},   {80, 81},   {84, 85},   {88, 89},
    {95, 96},   {108, 109}, {119, 120}, {130, 131}, {141, 142}, {152, 153}, {170, 171},
    {174, 175}, {178, 179}, {182, 183}, {186, 187}, {189, 190}, {389, 390}, {391, 392},
    {395, 396}, {400, 401}, {404, 411}, {415, 416}, {420, 421}, {425, 426}, {430, 431},
    {435, 436}};

constexpr BitRange kNewGameRanges[] = {
    {0, 3},     {10, 13},   {20, 23},   {27, 30},   {34, 37},   {41, 44},   {48, 51},
    {55, 58},   {62, 65},   {69, 72},   {76, 78},   {80, 82},   {84, 86},   {88, 91},
    {95, 97},   {100, 101}, {104, 105}, {108, 114}, {119, 125}, {130, 136}, {141, 147},
    {152, 164}, {170, 187}, {189, 391}, {395, 399}, {400, 454}};

// The two static replays' records and their atexit destructors.
constexpr uint32_t kReplay826D8520Records = 0x826FD440;
constexpr uint32_t kReplay826D8520Destructor = 0x825C0510;
constexpr uint32_t kReplay82816E50Records = 0x828452D0;
constexpr uint32_t kReplay82816E50Destructor = 0x825C0550;
constexpr uint32_t kStaticReplayRecords = 7;

void ConstructVectors(uint32_t object, uint32_t first, uint32_t count, uint32_t stride,
                      float w = 0.0f) {
  for (uint32_t i = 0; i < count; i++) {
    At<Vector>(object + first + stride * i)->w = w;
  }
}

// Part464::Part464 (sub_82104410)
void ConstructPart464(uint32_t part) {
  ConstructVectors(part, 0, 10, 16);
  ConstructVectors(part, 176, 6, 32);
  ConstructVectors(part, 384, 4, 16);
}

// Member1136::Member1136 (sub_82102A10)
void ConstructMember1136(uint32_t member) {
  ConstructVectors(member, 0, 3, 16);
  ConstructVectors(member, 64, 2, 32);
  ConstructVectors(member, 112, 2, 16);
  ConstructVectors(member, 336, 4, 16);
  ConstructVectors(member, 464, 2, 16);
  ConstructVectors(member, 512, 4, 16);
  for (uint32_t wheel = 0; wheel < 3; wheel++) {
    const uint32_t at = 736 + 368 * wheel;
    ConstructVectors(member, at, 2, 96);
    ConstructVectors(member, at + 112, 2, 32);
    ConstructVectors(member, at + 160, 3, 16);
  }
  ConstructVectors(member, 1840, 2, 32);
  ConstructVectors(member, 1888, 5, 16);
  ConstructVectors(member, 2000, 6, 16);
  ConstructVectors(member, 2416, 2, 16);
  ConstructVectors(member, 2480, 6, 16);
  ConstructVectors(member, 2864, 4, 16);
}

// Bits224::Fill (sub_820CCAB0), Bits480::Fill (sub_820CCB08)
void FillBits(u32_be* words, uint32_t word_count, uint32_t bits) {
  for (uint32_t i = 0; i < word_count; i++) {
    const uint32_t from = i * 32;
    uint32_t word = 0;
    if (bits >= from + 32) {
      word = 0xFFFFFFFFu;
    } else if (bits > from) {
      word = (1u << (bits - from)) - 1;
    }
    words[i] = word;
  }
}

template <size_t N>
void SetBitRanges(u32_be* words, uint32_t word_count, const BitRange (&ranges)[N]) {
  for (uint32_t i = 0; i < word_count; i++) {
    words[i] = 0;
  }
  for (const BitRange& range : ranges) {
    for (uint32_t bit = range.first; bit < range.end; bit++) {
      words[bit / 32] |= 1u << (bit % 32);
    }
  }
}

// Defaults::Init (sub_820CCB60): the ranges are what the original's bit by
// bit sets leave. The scratch set is filled, then cleared, so it ends cleared.
void InitDefaults() {
  SetBitRanges(At<u32_be>(kUnlockedBits), kSetWords, kUnlockedRanges);
  SetBitRanges(At<u32_be>(kNewGameBitsA), kSmallSetWords, {BitRange{0, 61}});
  SetBitRanges(At<u32_be>(kNewGameBitsB), kSmallSetWords, {BitRange{0, 199}});
  SetBitRanges(At<u32_be>(kNewGameBits), kSetWords, kNewGameRanges);
  for (uint32_t group = 0; group < kGroupCount; group++) {
    GroupBits* set = guest::Element<GroupBits>(kGroupBits, group);
    SetBitRanges(set->words, kSetWords, {kGroupRanges[group]});
  }
  u32_be* scratch = At<u32_be>(kScratchBits);
  for (uint32_t i = 0; i < kSetWords; i++) {
    scratch[i] = 0;
  }
}

// LoadingScreen::AddMovie (sub_82245658), OtherMovies::Add (sub_8228E658):
// sub_8211ABB8 runs even when the allocation failed.
void AddMovie(Guest& g, MovieList* list, uint32_t id) {
  uint32_t movie = game::memory::OperatorNew(g, kUiMovieBytes);  // operator new
  if (movie != 0) {
    movie = game::UiMovieConstruct(g, movie);
  }
  game::InitAnimationLists(At<game::UiMovie>(movie));
  game::UiMovieLoad(g, movie, id);
  const uint32_t index = list->count;
  list->count = index + 1;
  list->Movie(index) = movie;
}

// LoadingScreen::Free (sub_822456E0), OtherMovies::Free (sub_8228E7C0)
void FreeMovies(Guest& g, MovieList* list) {
  while (list->count != 0) {
    const uint32_t index = list->count - 1;
    list->count = index;
    const uint32_t movie = list->Movie(index);
    if (movie != 0) {
      game::UiMovieDestruct(g, At<game::UiMovie>(movie));  // UiMovie::~UiMovie
      game::memory::OperatorDelete(g, movie);              // operator delete
    }
  }
}

// Member4080::Member4080 (sub_82104800)
void ConstructMember4080(Member4080& member) {
  for (auto& part : member.shapes.parts) {
    ConstructPart464(AddressOf(&part));
  }
  ConstructVectors(AddressOf(member.shapes.field_928), 0, 2, 16);
  ConstructVectors(AddressOf(member.field_1056), 0, 2, 16);
  ConstructVectors(AddressOf(member.field_1104), 0, 2, 32);
}

// Record5232::Record5232 (sub_82104D90)
void ConstructRecord5232(Record5232& record) {
  const uint32_t address = AddressOf(&record);
  for (uint32_t i = 0; i < 5; i++) {
    ConstructVectors(address, 144 + 96 * i, 4, 16, 1.0f);
  }
  ConstructVectors(address, 624, 2, 16);
  ConstructVectors(address, 672, 3, 32);
  ConstructVectors(address, 752, 2, 32);
  ConstructVectors(address, 800, 2, 16);
  ConstructVectors(address, 960, 2, 16);
  ConstructVectors(address, 1008, 2, 80);
  ConstructVectors(address, 1104, 1, 16);
  ConstructMember1136(AddressOf(record.member_1136));
  ConstructMember4080(record.member_4080);
}

// InputRecordings::InputRecordings (sub_82105618)
void ConstructInputRecordings(InputRecordings& recordings) {
  for (Record5232& record : recordings.records_a) {
    ConstructRecord5232(record);
  }
  for (Record5232& record : recordings.records_b) {
    ConstructRecord5232(record);
  }
}

// Static replay StaticInit (sub_825BF238, sub_825BF340)
void InitStaticReplay(Guest& g, uint32_t records, uint32_t destructor) {
  for (uint32_t i = 0; i < kStaticReplayRecords; i++) {
    ConstructRecord5232(*guest::Element<Record5232>(records, i));
  }
  game::crt::AtExit(g, destructor);
}

// RaceData::Create (sub_82102390): sub_82102340 constructs it.
void CreateRaceData(Guest& g) {
  uint32_t data = game::memory::OperatorNew(g, 827904u);  // operator new
  if (data != 0) {
    data = game::RaceDataConstruct(g, At<game::RaceData>(data));
  }
  *At<u32_be>(kRaceData) = data;
}

// InputRecordings::Create (sub_82105678): +2238992 is cleared even when the
// allocation failed, as the original does.
uint32_t CreateInputRecordings(Guest& g) {
  const uint32_t recordings = game::memory::OperatorNew(g, uint32_t(sizeof(InputRecordings)));
  if (recordings != 0) {
    ConstructInputRecordings(*At<InputRecordings>(recordings));
  }
  *At<u32_be>(kInputRecordings) = recordings;
  *At<u32_be>(recordings + uint32_t(offsetof(InputRecordings, unknown_2238992))) = 0;
  return recordings;
}

// Replay::Create (sub_821056D0): +215372 = 1 is written even when the
// allocation failed, as the original does.
void CreateReplay(Guest& g) {
  const uint32_t address = game::memory::OperatorNew(g, uint32_t(sizeof(Replay)));
  if (address != 0) {
    for (Record5232& record : At<Replay>(address)->records) {
      ConstructRecord5232(record);
    }
  }
  *At<u32_be>(kReplay) = address;
  *At<u32_be>(address + uint32_t(offsetof(Replay, unknown_215372))) = 1;
}

// BootData::CreateObjects (sub_821059D8)
void CreateBootObjects(Guest& g) {
  game::CreateSave(g, 0);
  CreateRaceData(g);
  game::race_setup::ResetRaceData(g);
  InitDefaults();
  CreateInputRecordings(g);
  CreateReplay(g);
  game::InitDataTables(g);
  game::LoadDataTables(g);
}

// LoadingScreen::Load (sub_82245750)
void LoadLoadingScreen(Guest& g) {
  for (uint32_t word : kLoadingScreenWords) {
    *At<u32_be>(word) = 0;
  }
  for (uint32_t movie : kLoadingMovies) {
    AddMovie(g, At<MovieList>(kLoadingScreenMovies), movie);
  }
}

// OtherMovies::Load (sub_8228E6E0)
void LoadOtherMovies(Guest& g) {
  for (uint32_t i = 0; i < kOtherMovieIdCount; i++) {
    AddMovie(g, At<MovieList>(kOtherMovies), At<u32_be>(kOtherMovieIds)[i]);
  }
  for (uint32_t i = 0; i < kOtherMovieWordCount; i++) {
    At<u32_be>(kOtherMovieWords)[i] = 0;
  }
  *At<u32_be>(kOtherMovieWord) = 0;
  *At<u32_be>(kOtherMovieFlag) = 0;
  void* app = At<u32_be>(*At<u32_be>(game::kRenderManager));
  const uint32_t command_list =
      g.CallVirtual(At<u32_be>(g.CallVirtual(app, game::RenderManagerSlots::kScene)), game::RenderSceneSlots::kCommandList);
  const uint32_t renderer =
      g.CallVirtual(At<u32_be>(g.CallVirtual(app, game::RenderManagerSlots::kScene)), game::RenderSceneSlots::kRenderQueue);
  game::SetMovieRenderer(renderer, command_list);  // UiMovie::SetRenderer
}

constexpr uint32_t kMemRelease = 0x8000;
// The teardowns' debug messages.
constexpr uint32_t kFontFinalizeError = 0x82007C18;     // "error ... TSP_FontManager::Finalize"
constexpr uint32_t kMessagesFinalizeError = 0x82007DF8;  // "error ... TSP_MessageManager::Finalize"

// Font::ReleaseShaders: the vertex declaration, vertex shader and the four pixel shaders.
void ReleaseFontShaders(Guest& g, game::Font* font) {
  renderer::device::Release(
      g, At<renderer::device::ResourceHeader>(font->vertex_declaration));  // GPU resource Release
  renderer::device::Release(g, At<renderer::device::ResourceHeader>(font->vertex_shader));
  for (const u32_be& shader : font->pixel_shaders) {
    renderer::device::Release(g, At<renderer::device::ResourceHeader>(shader));
  }
}

// Font::Destroy: each page (its XPR, then the page) and page file, then the shaders
// with the GPU device held. The device sits at +80 of the original's 128-byte frame,
// where the unlock clears it.
void DestroyFont(Guest& g, game::Font* font) {
  guest::StackFrame frame(g.ctx, 128);
  for (int i = 0; i < game::Font::kPages; i++) {
    if (game::FontPage* page = font->pages[i]) {
      game::ReleaseXpr(g, &page->xpr);
      game::memory::OperatorDelete(g, font->pages[i]);  // operator delete
    }
    if (font->page_files[i] != 0) {
      game::memory::FreeVirtual(g, font->page_files[i], 0u, kMemRelease);  // VirtualFree
    }
  }
  u32_be* device = At<u32_be>(frame.Local(80));
  *device = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(font->video_output));  // VideoOutput::LockDevice
  ReleaseFontShaders(g, font);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(font->video_output), device);  // VideoOutput::UnlockDevice
}

// Font::Finalize: destroys and frees the font. With none (the second call of Text::Unload)
// the original's Font::Destroy reads through address 0; ours skips it.
void FinalizeFont(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so Font::Destroy's sits where it did.
  u32_be* slot = At<u32_be>(game::kFont);
  if (*slot != 0) {
    DestroyFont(g, At<game::Font>(*slot));
  }
  if (*slot != 0) {
    game::memory::FreeVirtual(g, *slot, 0u, kMemRelease);  // VirtualFree
    *slot = 0;
  } else {
    game::xapi::OutputDebugText(g, kFontFinalizeError);  // OutputDebugStringA
  }
}

// Strings::Finalize: the font again (already gone, so only its message), then the
// string table.
void FinalizeStrings(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  FinalizeFont(g);
  u32_be* slot = At<u32_be>(game::kStringTable);
  if (*slot != 0) {
    game::memory::FreeVirtual(g, *slot, 0u, kMemRelease);  // VirtualFree
    *slot = 0;
  } else {
    game::xapi::OutputDebugText(g, kMessagesFinalizeError);  // OutputDebugStringA
  }
}

// Text::Unload (sub_8210AF60)
void UnloadText(Guest& g) {
  FinalizeFont(g);
  FinalizeStrings(g);
}

}  // namespace

// BootData::Load (sub_821067A0): sub_822927E0 is probably
// GlobalMemoryStatus; its buffer is at +80 of the original's 128-byte frame.
void game::LoadBootData(Guest& g) {
  u32_be* loaded = At<u32_be>(kBootLoaded);
  if (*loaded != 0) {
    return;
  }
  *loaded = 1;
  struct BootLoadFrame {
    uint8_t linkage[80];
    uint8_t memory_status[32];
  };
  guest::StackFrame frame(g.ctx, 128);
  uint8_t* memory_status = At<BootLoadFrame>(frame.Local(0))->memory_status;
  game::xapi::MemoryStatusOf(g, reinterpret_cast<game::MemoryStatus*>(memory_status));
  game::ShadersLoadAll(g);
  game::TextLoad(g);
  CreateBootObjects(g);
  LoadLoadingScreen(g);
  LoadOtherMovies(g);
  game::InitCarParams(g);
  game::LoadCarParams(g);
  game::xapi::MemoryStatusOf(g, reinterpret_cast<game::MemoryStatus*>(memory_status));
}

namespace {


}  // namespace

#define SBX_DATA_LOAD_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

namespace game {

// BootData::Unload (sub_82106858): doesn't clear the loaded flag.
void UnloadBootData(Guest& g) {
  if (*At<u32_be>(kBootLoaded) == 0) {
    return;
  }
  game::FreeCarParams(g);
  FreeMovies(g, At<MovieList>(kOtherMovies));
  FreeMovies(g, At<MovieList>(kLoadingScreenMovies));
  game::TearDownBootObjects(g);
  UnloadText(g);
}

}  // namespace game

// LoadingScreen::Load.
extern "C" GUEST_FUNC(sub_82245750) {
  SBX_DATA_LOAD_FALLBACK(sub_82245750)
  LoadLoadingScreen(g);
}

// LoadingScreen::AddMovie: r3 the movie's asset id.
extern "C" GUEST_FUNC(sub_82245658) {
  SBX_DATA_LOAD_FALLBACK(sub_82245658)
  AddMovie(g, At<MovieList>(kLoadingScreenMovies), ctx.r3.u32);
}

// OtherMovies::Add: r3 the movie's asset id.
extern "C" GUEST_FUNC(sub_8228E658) {
  SBX_DATA_LOAD_FALLBACK(sub_8228E658)
  AddMovie(g, At<MovieList>(kOtherMovies), ctx.r3.u32);
}

// LoadingScreen::Free and OtherMovies::Free.
extern "C" GUEST_FUNC(sub_822456E0) {
  SBX_DATA_LOAD_FALLBACK(sub_822456E0)
  FreeMovies(g, At<MovieList>(kLoadingScreenMovies));
}

extern "C" GUEST_FUNC(sub_8228E7C0) {
  SBX_DATA_LOAD_FALLBACK(sub_8228E7C0)
  FreeMovies(g, At<MovieList>(kOtherMovies));
}

// OtherMovies::Load.
extern "C" GUEST_FUNC(sub_8228E6E0) {
  SBX_DATA_LOAD_FALLBACK(sub_8228E6E0)
  LoadOtherMovies(g);
}

// Defaults::Init.
extern "C" GUEST_FUNC(sub_820CCB60) {
  SBX_DATA_LOAD_FALLBACK(sub_820CCB60)
  InitDefaults();
}

// Text::Unload.
extern "C" GUEST_FUNC(sub_8210AF60) {
  SBX_DATA_LOAD_FALLBACK(sub_8210AF60)
  UnloadText(g);
}

// BootData::Unload.
extern "C" GUEST_FUNC(sub_82106858) {
  SBX_DATA_LOAD_FALLBACK(sub_82106858)
  UnloadBootData(g);
}

// InputRecordings::InputRecordings: r3 the recordings, returned.
extern "C" GUEST_FUNC(sub_82105618) {
  SBX_DATA_LOAD_FALLBACK(sub_82105618)
  ConstructInputRecordings(*At<InputRecordings>(ctx.r3.u32));
}

// Replay826D8520::StaticInit and Replay82816E50::StaticInit.
void game::StaticInitReplay826D8520(Guest& g) {
  InitStaticReplay(g, kReplay826D8520Records, kReplay826D8520Destructor);
}
extern "C" GUEST_FUNC(sub_825BF238) {
  SBX_DATA_LOAD_FALLBACK(sub_825BF238)
  game::StaticInitReplay826D8520(g);
}

void game::StaticInitReplay82816E50(Guest& g) {
  InitStaticReplay(g, kReplay82816E50Records, kReplay82816E50Destructor);
}
extern "C" GUEST_FUNC(sub_825BF340) {
  SBX_DATA_LOAD_FALLBACK(sub_825BF340)
  game::StaticInitReplay82816E50(g);
}

// Part464::Part464: r3 the part, returned.
extern "C" GUEST_FUNC(sub_82104410) {
  SBX_DATA_LOAD_FALLBACK(sub_82104410)
  ConstructPart464(ctx.r3.u32);
}

// Member4080::Member4080: r3 the member, returned.
extern "C" GUEST_FUNC(sub_82104800) {
  SBX_DATA_LOAD_FALLBACK(sub_82104800)
  ConstructMember4080(*At<Member4080>(ctx.r3.u32));
}

// Member1136::Member1136: r3 the member, returned.
extern "C" GUEST_FUNC(sub_82102A10) {
  SBX_DATA_LOAD_FALLBACK(sub_82102A10)
  ConstructMember1136(ctx.r3.u32);
}

// Record5232::Record5232: r3 the record, returned.
extern "C" GUEST_FUNC(sub_82104D90) {
  SBX_DATA_LOAD_FALLBACK(sub_82104D90)
  ConstructRecord5232(*At<Record5232>(ctx.r3.u32));
}

// Bits224::Fill: 7 words, bits 0 to 198 set.
extern "C" GUEST_FUNC(sub_820CCAB0) {
  SBX_DATA_LOAD_FALLBACK(sub_820CCAB0)
  FillBits(At<u32_be>(ctx.r3.u32), 7, 199);
}

// Bits480::Fill: 15 words, bits 0 to 453 set.
extern "C" GUEST_FUNC(sub_820CCB08) {
  SBX_DATA_LOAD_FALLBACK(sub_820CCB08)
  FillBits(At<u32_be>(ctx.r3.u32), 15, 454);
}

// RaceData::Create.
extern "C" GUEST_FUNC(sub_82102390) {
  SBX_DATA_LOAD_FALLBACK(sub_82102390)
  CreateRaceData(g);
}

// InputRecordings::Create: returns the recordings.
extern "C" GUEST_FUNC(sub_82105678) {
  SBX_DATA_LOAD_FALLBACK(sub_82105678)
  ctx.r3.u64 = CreateInputRecordings(g);
}

// Replay::Create.
extern "C" GUEST_FUNC(sub_821056D0) {
  SBX_DATA_LOAD_FALLBACK(sub_821056D0)
  CreateReplay(g);
}

// BootData::CreateObjects.
extern "C" GUEST_FUNC(sub_821059D8) {
  SBX_DATA_LOAD_FALLBACK(sub_821059D8)
  CreateBootObjects(g);
}

// BootData::Load.
extern "C" GUEST_FUNC(sub_821067A0) {
  SBX_DATA_LOAD_FALLBACK(sub_821067A0)
  game::LoadBootData(g);
}

// Font::ReleaseShaders, Font::Destroy, Font::Finalize, Strings::Finalize
extern "C" GUEST_FUNC(sub_82108B28) {
  SBX_DATA_LOAD_FALLBACK(sub_82108B28)
  ReleaseFontShaders(g, At<game::Font>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82109520) {
  SBX_DATA_LOAD_FALLBACK(sub_82109520)
  DestroyFont(g, At<game::Font>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82109B68) {
  SBX_DATA_LOAD_FALLBACK(sub_82109B68)
  FinalizeFont(g);
}

extern "C" GUEST_FUNC(sub_8210A608) {
  SBX_DATA_LOAD_FALLBACK(sub_8210A608)
  FinalizeStrings(g);
}
