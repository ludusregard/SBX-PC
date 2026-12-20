// The game's movie player: the global player the boot
// and the menus drive (Movies::Set, Play, Start, Stop, Pause, Resume,
// Release, IsFinished), and the movie's own open, tick handler and listener
// (vtable 0x820028E8, slots 8 to 10). The movie's other slots are SBX's
// player (hooks/movies.cpp) and Open isn't called.

#include "base/settings.h"
#include "game/command_list.h"
#include "game/guest_types.h"
#include "game/critical_section.h"
#include "game/library_leftovers.h"
#include "game/memory.h"
#include "game/threads.h"
#include "game/movie_player.h"
#include "game/app_start_up.h"
#include "game/file_layer.h"
#include "game/video_output.h"


namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;


// The player the boot and menus use, and the movies' names by number.
constexpr uint32_t kPlayer = 0x826B19BC;
constexpr uint32_t kMovieNames = 0x825F0BCC;

// The player's virtuals (the Movie's).
struct MovieSlots {
  static constexpr uint32_t kPlay = 1;
  static constexpr uint32_t kStart = 2;
  static constexpr uint32_t kStop = 3;
  static constexpr uint32_t kPause = 4;
  static constexpr uint32_t kResume = 5;
  static constexpr uint32_t kGetState = 6;
  static constexpr uint32_t kRelease = 7;
  static constexpr uint32_t kOpen = 8;
  static constexpr uint32_t kOnTick = 9;
  static constexpr uint32_t kOnMessage = 10;
};

// The movie (its fields the code below uses).
struct Movie {
  u32_be vtable;
  u32_be services;  // Slot 4 gives the renderer service.
  u32_be file_system;  // The movie's file wrapper (MovieWrapper); slot 0 opens a file.
  // A listener interface (+12, its second vtable at +16) and a tick
  // handler interface (+36).
  u32_be listener_vtable;
  u32_be listener_vtable_2;
  u32_be unknown_20[2];
  uint8_t unknown_28[3];
  uint8_t unknown_31[5];
  u32_be handler_vtable;
  u32_be unknown_40[2];
  char path[260];
  u32_be state;  // 2 playing, 3 paused.
};
GUEST_SIZE(Movie, 312);
GUEST_OFFSET(Movie, path, 48);
GUEST_OFFSET(Movie, handler_vtable, 36);
GUEST_OFFSET(Movie, state, 308);

void* Player() { return At<void>(*At<u32_be>(kPlayer)); }

}  // namespace

// Movies::Set (sub_820A4588): the player is `source`'s virtual 11.
void game::MoviesSet(Guest& g, uint32_t source) {
  constexpr uint32_t kGetPlayerSlot = 11;
  guest::StackFrame frame(g.ctx, 96);
  *At<u32_be>(kPlayer) = g.CallVirtual(At<void>(source), kGetPlayerSlot);
}


// Movies::IsFinished (sub_820A4678): the player's state as 0 to 3. A state
// above 3 answers the original's stack word at +80, which it never writes.
uint32_t game::MoviesState(Guest& g) {
  constexpr uint32_t kUnwrittenWord = 80;
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t state = g.CallVirtual(Player(), MovieSlots::kGetState);
  if (state <= 3) {
    return state;
  }
  return *At<u32_be>(frame.Local(kUnwrittenWord));
}

namespace {

// Movie::Open (slot 8, sub_820AE4B8): opens the file named at +48 under the
// game's path, with the display's device held; a failed open is a read error.
void OpenMovie(Guest& g, Movie* movie) {
  constexpr uint32_t kGetRendererSlot = 4;
  constexpr uint32_t kGetDisplaySlot = 3;
  constexpr uint32_t kOpenSlot = 0;
  constexpr uint32_t kDevice = 80;
  constexpr uint32_t kPath = 96;
  guest::StackFrame frame(g.ctx, 384);
  const uint32_t path = frame.Local(kPath);
  game::GamePathConstruct(path);
  const uint32_t renderer = g.CallVirtual(At<void>(movie->services), kGetRendererSlot);
  const uint32_t display = g.CallVirtual(At<void>(renderer), kGetDisplaySlot);
  *At<u32_be>(frame.Local(kDevice)) = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(display));  // Holds the device.
  const uint32_t name = game::GamePathSetGame(g, path, AddressOf(movie->path));
  const uint32_t failed = g.CallVirtual(At<void>(movie->file_system), kOpenSlot,
                                        uint32_t(*At<u32_be>(frame.Local(kDevice))), name);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(display), At<guest::u32_be>(frame.Local(kDevice)));  // Lets the device go.
  if (int32_t(failed) != 0) {
    game::ReportReadError(g);
  }
  game::GamePathConstruct(path);  // GamePath::~GamePath
}

// Movie::OnTick (slot 9, sub_820AE570): while playing or paused, queues
// render command 28 (this movie) and a 168-byte frame record on the renderer.
void MovieOnTick(Guest& g, Movie* movie) {
  constexpr uint32_t kGetRendererSlot = 3;
  constexpr uint32_t kCommandListSlot = 1;
  constexpr uint32_t kQueueSlot = 2;
  constexpr uint32_t kSubmitSlot = 4;
  constexpr uint32_t kDrawMovieCommand = 28;
  constexpr uint32_t kRecordBytes = 168;
  guest::StackFrame frame(g.ctx, 128);
  const int32_t state = int32_t(uint32_t(movie->state));
  if (state != 2 && state != 3) {
    return;
  }
  const uint32_t renderer = g.CallVirtual(At<void>(movie->services), kGetRendererSlot);
  const uint32_t commands = g.CallVirtual(At<void>(renderer), kCommandListSlot);
  const uint32_t queue = g.CallVirtual(At<void>(renderer), kQueueSlot);
  game::CommandListOpenChunk(g, At<game::CommandList>(commands));  // Begin
  const uint32_t record = game::CommandListTake(g, At<game::CommandList>(commands), 1u);  // Reserve
  u32_be* command = At<u32_be>(game::CommandListTake(g, At<game::CommandList>(commands), 1u));
  command[1] = AddressOf(movie);
  command[0] = kDrawMovieCommand;
  game::CommandListCloseChunk(At<game::CommandList>(commands));  // End
  guest::u16_be* halves = At<guest::u16_be>(record);
  halves[0] = 0;
  halves[1] = 0;
  At<u32_be>(record)[1] = 0;
  const uint32_t count = game::CommandListChunkSlots(At<game::CommandList>(commands));
  At<u32_be>(record)[3] = 0;
  At<u32_be>(record)[2] = count - 1;
  g.ctx.f1.f64 = 0.0;  // [0x82000A24]
  g.CallVirtual(At<void>(queue), kSubmitSlot, record, kRecordBytes);
}

// Movie::OnMessage (slot 10, sub_820AE668): on message 6 it takes its tick
// handler and listener (key 1) off the app interface (its slots 6 and 5).
void MovieOnMessage(Guest& g, uint32_t app, const u32_be* message) {
  constexpr uint32_t kRemoveTickHandlerSlot = 6;
  constexpr uint32_t kRemoveListenerSlot = 5;
  guest::StackFrame frame(g.ctx, 112);
  if (*message != 6) {
    return;
  }
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = 1;
  g.CallVirtual(At<void>(app), kRemoveTickHandlerSlot, key);
  *key = 1;
  g.CallVirtual(At<void>(app), kRemoveListenerSlot, key);
}

// --- The movie's file wrapper (the Movie's +8) ---

// MovieWrapper::MovieWrapper (sub_82579370): a lock and the library's player.
// SBX's player plays the movie (hooks/movies.cpp) and the library's player is never made, so the wrapper never reaches the
// movie library.
struct MovieWrapperBlock {
  uint8_t lock[28];  // A critical section.
  u32_be player;     // The library's player; 0 when none.
};
GUEST_SIZE(MovieWrapperBlock, 32);

struct MovieWrapper {
  static constexpr uint32_t kVtable = 0x82069A70;

  u32_be vtable;
  u32_be block;  // MovieWrapperBlock

  MovieWrapperBlock* Block() const { return At<MovieWrapperBlock>(block); }
};
GUEST_SIZE(MovieWrapper, 8);

// The library's player callback: an empty function (0x821611F0).
constexpr uint32_t kEmptyCallback = 0x821611F0;

void Lock(Guest& g, MovieWrapper* wrapper) {
  game::CriticalSectionEnter(g, AddressOf(wrapper->Block()));
}
void Unlock(Guest& g, MovieWrapper* wrapper) {
  game::kernel::LeaveCriticalSection(g, AddressOf(wrapper->Block()));  // LeaveCriticalSection
}

MovieWrapper* MovieWrapperConstruct(Guest& g, MovieWrapper* wrapper) {
  wrapper->vtable = MovieWrapper::kVtable;
  MovieWrapperBlock* block =
      At<MovieWrapperBlock>(game::memory::OperatorNew(g, 32u));  // operator new
  if (block != nullptr) {
    game::CriticalSectionInit(g, AddressOf(block));
  }
  wrapper->block = AddressOf(block);
  block->player = 0;
  return wrapper;
}

// MovieWrapper::Release (slot 6, sub_825793E0): the library's player released.
void MovieWrapperRelease(Guest& g, MovieWrapper* wrapper) {
  if (wrapper->Block()->player != 0) {
    game::library::ReleaseMoviePlayer(g, uint32_t(wrapper->Block()->player));  // The movie library's release
    wrapper->Block()->player = 0;
  }
}

// MovieWrapper::~MovieWrapper (sub_825794A0). The lock's own destructor is
// an empty function.
void MovieWrapperDestruct(Guest& g, MovieWrapper* wrapper) {
  wrapper->vtable = MovieWrapper::kVtable;
  MovieWrapperRelease(g, wrapper);
  if (MovieWrapperBlock* block = wrapper->Block()) {
    game::memory::OperatorDelete(g, block);  // operator delete
  }
}

// MovieWrapper::Open (slot 0, sub_82579428): r4 the display's device, r5 the
// movie's path. The library makes its player and takes an empty callback; 0
// is success. With SBX's player nothing is opened here (Movie::Open isn't
// called then) and it answers success.
uint32_t MovieWrapperOpen(Guest& g, MovieWrapper* wrapper, uint32_t device, uint32_t path) {
  Lock(g, wrapper);
  uint32_t result = 0;
  Unlock(g, wrapper);
  return result;
}

}  // namespace

namespace game {

// The movie's vtables, its interfaces' and their bases' (read-only data).
constexpr uint32_t kMovieVtable = 0x820028E8;
constexpr uint32_t kMovieListenerVtable = 0x82002820;
constexpr uint32_t kMovieListenerVtable2 = 0x82002818;
constexpr uint32_t kMovieHandlerVtable = 0x820028DC;
constexpr uint32_t kListenerBaseVtable = 0x82000EB0;
constexpr uint32_t kListenerBaseVtable2 = 0x82000AB8;
constexpr uint32_t kListenerBaseVtable2First = 0x82000BB8;
constexpr uint32_t kHandlerBaseVtable = 0x82000AC0;

// The app interface's virtuals the movie registers with.
constexpr uint32_t kAddListenerSlot = 1;
constexpr uint32_t kAddTickHandlerSlot = 2;

// Movie::Movie (sub_820AE970): the movie with its file wrapper, registered
// with the app (`set_up` the app interface and the file system) as a tick
// handler and a listener (key 1 each, bound to its OnTick and OnMessage).
uint32_t MovieConstruct(Guest& g, uint32_t address, const u32_be* set_up) {
  guest::StackFrame frame(g.ctx, 160);
  Movie* movie = At<Movie>(address);
  movie->vtable = kMovieVtable;
  movie->services = uint32_t(set_up[1]);
  movie->listener_vtable_2 = kListenerBaseVtable2;
  movie->unknown_20[0] = 0;
  movie->unknown_20[1] = 0;
  movie->unknown_28[0] = 0;
  movie->unknown_28[1] = 1;
  movie->unknown_28[2] = 0;
  movie->listener_vtable = kMovieListenerVtable;
  movie->listener_vtable_2 = kMovieListenerVtable2;
  movie->handler_vtable = kMovieHandlerVtable;
  movie->unknown_40[0] = 0;
  movie->unknown_40[1] = 0;
  const uint32_t wrapper = memory::OperatorNew(g, 8u);                    // operator new
  movie->file_system =
      wrapper != 0 ? AddressOf(MovieWrapperConstruct(g, At<MovieWrapper>(wrapper))) : 0;  // MovieWrapper::MovieWrapper
  // The key record (+80, its second word unwritten) and the bound calls.
  struct Binding {
    u32_be vtable;
    u32_be object;
    u32_be function;
  };
  u32_be* key = At<u32_be>(frame.Local(80));
  Binding* tick = At<Binding>(frame.Local(88));
  Binding* message = At<Binding>(frame.Local(104));
  void* app = At<void>(set_up[0]);
  key[0] = 1;
  tick->vtable = kMovieHandlerVtable;
  tick->object = address;
  tick->function = 0x820AE6F0;  // Movie::OnTick's call
  g.CallVirtual(app, kAddTickHandlerSlot, key, tick);
  key[0] = 1;
  key[2] = kHandlerBaseVtable;
  message->vtable = kMovieHandlerVtable;
  message->object = address;
  message->function = 0x820AE700;  // Movie::OnMessage's call
  g.CallVirtual(At<void>(set_up[0]), kAddListenerSlot, key, message);
  movie->state = 0;
  return address;
}

// Movie::~Movie (sub_820AE8E0): the file wrapper deleted (its slot 7), the
// interfaces back to their bases' vtables.
void MovieDestruct(Guest& g, uint32_t address) {
  guest::StackFrame frame(g.ctx, 96);
  Movie* movie = At<Movie>(address);
  movie->vtable = kMovieVtable;
  if (movie->file_system != 0) {
    constexpr uint32_t kDeleteSlot = 7;
    g.CallVirtual(At<void>(movie->file_system), kDeleteSlot, 1u);
  }
  movie->handler_vtable = kHandlerBaseVtable;
  movie->listener_vtable_2 = kListenerBaseVtable2First;
  movie->listener_vtable_2 = kListenerBaseVtable2;
  movie->listener_vtable = kListenerBaseVtable;
}

}  // namespace game

#define SBX_MOVIE_PLAYER_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// Movies::Set: r3 the object whose virtual 11 is the player. Clear forgets it.
extern "C" GUEST_FUNC(sub_820A4588) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820A4588)
  game::MoviesSet(g, ctx.r3.u32);
}

void game::MoviesClear() { *At<u32_be>(kPlayer) = 0; }
extern "C" GUEST_FUNC(sub_820A45C0) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820A45C0)
  game::MoviesClear();
}

// Movies::Play: r3 the movie's number.
void game::MoviesPlay(Guest& g, uint32_t number) {
  const uint32_t name = *guest::Element<u32_be>(kMovieNames, number);
  g.CallVirtual(Player(), MovieSlots::kPlay, name);
}
extern "C" GUEST_FUNC(sub_820A45D0) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820A45D0)
  game::MoviesPlay(g, ctx.r3.u32);
}

// Movies::Start, Stop, Pause, Resume and Release: the player's own.
#define SBX_MOVIE_PLAYER_CALL(name, function, slot)                \
  void game::function(Guest& g) { g.CallVirtual(Player(), slot); } \
  extern "C" GUEST_FUNC(name) {                                    \
    SBX_MOVIE_PLAYER_FALLBACK(name)                                \
    game::function(g);                                             \
  }

SBX_MOVIE_PLAYER_CALL(sub_820A4600, MoviesStart, MovieSlots::kStart)
SBX_MOVIE_PLAYER_CALL(sub_820A4618, MoviesStop, MovieSlots::kStop)
SBX_MOVIE_PLAYER_CALL(sub_820A4630, MoviesPause, MovieSlots::kPause)
SBX_MOVIE_PLAYER_CALL(sub_820A4648, MoviesResume, MovieSlots::kResume)
SBX_MOVIE_PLAYER_CALL(sub_820A4660, MoviesRelease, MovieSlots::kRelease)

#undef SBX_MOVIE_PLAYER_CALL

// Movies::IsFinished: the player's state.
extern "C" GUEST_FUNC(sub_820A4678) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820A4678)
  ctx.r3.u64 = game::MoviesState(g);
}

// The player interface's deleting destructor (vtable 0x82002108): r4 the flags.
extern "C" GUEST_FUNC(sub_820A46E8) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820A46E8)
  constexpr uint32_t kBaseVtable = 0x82002108;
  const uint32_t object = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 96);
  *At<u32_be>(object) = kBaseVtable;
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
  ctx.r3.u64 = object;
}

// Movie::Open, OnTick and OnMessage (r4 the app interface, r5 the message).
extern "C" GUEST_FUNC(sub_820AE4B8) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820AE4B8)
  OpenMovie(g, At<Movie>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820AE570) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820AE570)
  MovieOnTick(g, At<Movie>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820AE668) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820AE668)
  MovieOnMessage(g, ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// Calls to the movie's own Open, OnTick and OnMessage (the rest passed on).
#define SBX_MOVIE_PLAYER_SELF(name, slot)                  \
  extern "C" GUEST_FUNC(name) {                            \
    SBX_MOVIE_PLAYER_FALLBACK(name)                        \
    g.CallVirtual(At<void>(ctx.r3.u32), slot);             \
  }

SBX_MOVIE_PLAYER_SELF(sub_820AE6E0, MovieSlots::kOpen)
SBX_MOVIE_PLAYER_SELF(sub_820AE6F0, MovieSlots::kOnTick)
SBX_MOVIE_PLAYER_SELF(sub_820AE700, MovieSlots::kOnMessage)

#undef SBX_MOVIE_PLAYER_SELF

// --- The movie's file wrapper ---

extern "C" GUEST_FUNC(sub_82579370) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_82579370)
  ctx.r3.u64 = AddressOf(MovieWrapperConstruct(g, At<MovieWrapper>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_825794A0) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_825794A0)
  MovieWrapperDestruct(g, At<MovieWrapper>(ctx.r3.u32));
}

// Slot 7, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_82579510) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_82579510)
  MovieWrapper* wrapper = At<MovieWrapper>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  MovieWrapperDestruct(g, wrapper);
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, wrapper);  // operator delete
  }
  ctx.r3.u64 = AddressOf(wrapper);
}

extern "C" GUEST_FUNC(sub_82579428) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_82579428)
  ctx.r3.u64 = MovieWrapperOpen(g, At<MovieWrapper>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_825793E0) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_825793E0)
  MovieWrapperRelease(g, At<MovieWrapper>(ctx.r3.u32));
}

// Slots 2 to 4: the lock taken and given back.
extern "C" GUEST_FUNC(sub_82579338) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_82579338)
  MovieWrapper* wrapper = At<MovieWrapper>(ctx.r3.u32);
  Lock(g, wrapper);
  Unlock(g, wrapper);
}

// Slot 5: the library's player.
extern "C" GUEST_FUNC(sub_82579328) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_82579328)
  ctx.r3.u64 = At<MovieWrapper>(ctx.r3.u32)->Block()->player;
}

// Movie::Movie: r3 the movie, r4 the set-up (the app interface, the file
// system). Returns the movie.
extern "C" GUEST_FUNC(sub_820AE970) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820AE970)
  ctx.r3.u64 = game::MovieConstruct(g, ctx.r3.u32, At<u32_be>(ctx.r4.u32));
}

// Movie::~Movie: r3 the movie.
extern "C" GUEST_FUNC(sub_820AE8E0) {
  SBX_MOVIE_PLAYER_FALLBACK(sub_820AE8E0)
  game::MovieDestruct(g, ctx.r3.u32);
}
