// The game's `Movie` class, vtable slots 0-7, over the guest object on our own
// player (movies/player.h) instead of the game's movie library. The open's
// command at +12 is no longer run; its status is set to done when the player
// opens, since the slots test it. The wrapper at +8 and the library aren't
// called. Adapters: src/hooks/movies.cpp.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace movies::movie {

// The folder containing DATA. Set once at start-up (SbxApp::OnPostSetup).
void SetDataRoot(const std::filesystem::path& root);

// The cutscenes' language code (--movie_language, else --language), or empty for the disc's.
std::string Language();

// The first file in <data_root>/ADDON_DATA/LANGUAGE/<code>/MOVIE whose name
// without extension is `stem`, case ignored; else the same in LANGUAGE/JP/MOVIE.
// Empty if neither has it. See docs/game_data.md.
std::filesystem::path FindLocalized(const std::filesystem::path& data_root,
                                    const std::string& stem);

constexpr uint32_t kCommandStatus = 24;
constexpr uint32_t kPath = 48;
constexpr uint32_t kPathBytes = 260;
constexpr uint32_t kState = 308;  // read by the game
constexpr uint32_t kCommandDone = 3;

// kLoaded also means ended.
enum State : uint32_t { kNone = 0, kLoaded = 1, kPlaying = 2, kPaused = 3 };

// Slot 1, Movie::Play (sub_820AEAF8): the language's movie of the same name
// plays in the disc's place; with --skip_cutscenes it ends at once.
void Play(uint8_t* base, uint32_t movie, uint32_t path);

// Slots 2-6 (sub_820AE3C8, sub_820AE710, sub_820AE780, sub_820AE7E0,
// sub_820AE968). Each tests the open's status first, as the originals do.
void Start(uint8_t* base, uint32_t movie);
void Stop(uint8_t* base, uint32_t movie);
void Pause(uint8_t* base, uint32_t movie);
void Resume(uint8_t* base, uint32_t movie);
uint32_t GetState(uint8_t* base, uint32_t movie);

// Slot 7, Movie::Release (sub_820AE410): closes the player unless playing.
void Release(uint8_t* base, uint32_t movie);

// Slot 0, Movie::RenderFrame (sub_820AE840): on the render thread from
// command 28; draws over render target 0.
void RenderFrame(uint8_t* base, uint32_t movie);

}  // namespace movies::movie
