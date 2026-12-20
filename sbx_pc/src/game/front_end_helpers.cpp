// Front-end screen helpers: the front-end modes' releases (types
// 2, 4, 5, 9, 10 and 12): each frees its block, stops the menu cues it started, drops
// its strings and deletes the UI movies.

#include "base/settings.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/race_screens.h"
#include "game/sound_layer.h"
#include "game/strings.h"
#include "game/type67_modes.h"
#include "game/ui_movie_text.h"


namespace {

using game::Mode852;
using game::AudioManagerSlots;
using guest::At;
using guest::Guest;
using guest::u32_be;


constexpr uint32_t kSoundManager = 0x826B5960;  // Writable: the AudioManager.

// A cue's numbers, built on the caller's frame (the sound manager takes their
// addresses: the bank's, then the cue's).
struct CueWords {
  u32_be cue;
  u32_be bank;
};
GUEST_SIZE(CueWords, 8);

uint32_t SoundManager() { return *At<u32_be>(kSoundManager); }

bool CuePlaying(Guest& g, CueWords* words, uint32_t cue, uint32_t bank) {
  words->cue = cue;
  words->bank = bank;
  return uint8_t(g.CallVirtual(At<u32_be>(SoundManager()), AudioManagerSlots::kIsCuePlaying,
                               &words->bank, &words->cue)) != 0;
}

void StopCue(Guest& g, CueWords* words, uint32_t cue, uint32_t bank) {
  words->cue = cue;
  words->bank = bank;
  g.CallVirtual(At<u32_be>(SoundManager()), AudioManagerSlots::kStopCue, &words->bank,
                &words->cue);
}

// A cue stopped when it's playing; `words` two records on the frame (asked, then stop).
void StopIfPlaying(Guest& g, CueWords* words, uint32_t cue, uint32_t bank) {
  if (CuePlaying(g, &words[0], cue, bank)) {
    StopCue(g, &words[1], cue, bank);
  }
}

// The block VirtualFree'd (sub_82292D70).
void FreeBlock(Guest& g, Mode852* mode) {
  game::FreePages(g, mode->unknown_848);
  mode->unknown_848 = 0;
}

// Strings::Release of the mode's strings, then UiMovies::DeleteAll (its r3 returned).
uint32_t DropStringsAndMovies(Guest& g, uint32_t strings) {
  game::StringsRelease(g, At<game::StringTable>(uint32_t(*At<u32_be>(game::kStringTable))), strings);  // Strings::Release
  game::UiMoviesDeleteAll(g);
  return g.ctx.r3.u32;  // As UiMovies::DeleteAll left it.
}

constexpr uint32_t kMenuBank = 1;  // The menu sounds' bank.

// ModeType2::Release: cues 0 and 2.
uint32_t ReleaseModeType2(Guest& g, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 144);
  CueWords* words = At<CueWords>(frame.Local(80));
  FreeBlock(g, mode);
  StopIfPlaying(g, &words[0], 0, kMenuBank);
  StopIfPlaying(g, &words[2], 2, kMenuBank);
  game::StandSceneRelease(g);
  return DropStringsAndMovies(g, 0x100BB);
}

// ModeType4::Release: cue 1 stopped after the movies are gone.
uint32_t ReleaseModeType4(Guest& g, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 112);
  CueWords* words = At<CueWords>(frame.Local(80));
  FreeBlock(g, mode);
  DropStringsAndMovies(g, 3);
  StopCue(g, words, 1, kMenuBank);
  return g.ctx.r3.u32;
}

// ModeType5::Release and ModeType9::Release: one cue.
uint32_t ReleaseModeWithCue(Guest& g, Mode852* mode, uint32_t cue, uint32_t strings) {
  guest::StackFrame frame(g.ctx, 128);
  CueWords* words = At<CueWords>(frame.Local(80));
  FreeBlock(g, mode);
  StopIfPlaying(g, words, cue, kMenuBank);
  return DropStringsAndMovies(g, strings);
}

// ModeType10::Release
uint32_t ReleaseModeType10(Guest& g, Mode852* mode) {
  FreeBlock(g, mode);
  return DropStringsAndMovies(g, 11);
}

// ModeType12::Release
uint32_t ReleaseModeType12(Guest& g, Mode852* mode) {
  FreeBlock(g, mode);
  game::StandSceneRelease(g);
  return DropStringsAndMovies(g, 59);
}

}  // namespace

#define SBX_FRONT_END_HELPERS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                     \
  Guest g(ctx, base);                        \
  Mode852* mode = At<Mode852>(ctx.r3.u32);

// The modes' releases: r3 the mode.
extern "C" GUEST_FUNC(sub_82194A90) {  // ModeType2::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_82194A90)
  ctx.r3.u64 = ReleaseModeType2(g, mode);
}

extern "C" GUEST_FUNC(sub_82222610) {  // ModeType4::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_82222610)
  ReleaseModeType4(g, mode);
}

extern "C" GUEST_FUNC(sub_8222D638) {  // ModeType5::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_8222D638)
  ctx.r3.u64 = ReleaseModeWithCue(g, mode, 3, 59);
}

extern "C" GUEST_FUNC(sub_8225B0C8) {  // ModeType9::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_8225B0C8)
  ctx.r3.u64 = ReleaseModeWithCue(g, mode, 2, 171);
}

extern "C" GUEST_FUNC(sub_82285B90) {  // ModeType10::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_82285B90)
  ctx.r3.u64 = ReleaseModeType10(g, mode);
}

extern "C" GUEST_FUNC(sub_822752A8) {  // ModeType12::Release
  SBX_FRONT_END_HELPERS_FALLBACK(sub_822752A8)
  ctx.r3.u64 = ReleaseModeType12(g, mode);
}
