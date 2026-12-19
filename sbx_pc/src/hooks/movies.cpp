// The game's movie class on our FFmpeg player (src/movies/movie.h). Slot 8
// (Movie::Open) is no longer called; slots 9 and 10 (the tick handler that
// queues command 28, and the listener) stay recompiled. Callers read r3 only
// from GetState; the rest leave it as it came.

#include "base/settings.h"
#include "guest.h"

#include "movies/movie.h"

SBX_SETTING_BOOL(play_movies_with_ffmpeg, true, "Game", "Movies", "", sbx::kRestart);

namespace mv = movies::movie;

#define SBX_MOVIE(address, ...)                     \
  extern "C" REX_FUNC(sub_##address) {              \
    REX_FUNC_PROLOGUE();                            \
    if (!SBX_GET(play_movies_with_ffmpeg)) {    \
      __imp__sub_##address(ctx, base);              \
      return;                                       \
    }                                               \
    __VA_ARGS__;                                    \
  }

SBX_MOVIE(820AEAF8, mv::Play(base, ctx.r3.u32, ctx.r4.u32))
SBX_MOVIE(820AE3C8, mv::Start(base, ctx.r3.u32))
SBX_MOVIE(820AE710, mv::Stop(base, ctx.r3.u32))
SBX_MOVIE(820AE780, mv::Pause(base, ctx.r3.u32))
SBX_MOVIE(820AE7E0, mv::Resume(base, ctx.r3.u32))
SBX_MOVIE(820AE968, ctx.r3.u64 = mv::GetState(base, ctx.r3.u32))
SBX_MOVIE(820AE410, mv::Release(base, ctx.r3.u32))

#undef SBX_MOVIE

// Movie::RenderFrame, on the render thread from command 28.
extern "C" REX_FUNC(sub_820AE840) {
  REX_FUNC_PROLOGUE();
  if (SBX_GET(play_movies_with_ffmpeg)) {
    mv::RenderFrame(base, ctx.r3.u32);
  } else {
    __imp__sub_820AE840(ctx, base);  // reach: unused with play_movies_with_ffmpeg
  }
}
