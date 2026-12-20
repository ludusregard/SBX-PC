// The sidecar save for addon cars (launcher/car_saves.h has the format and the
// rules): the stock save file is written with no addon content, the addon
// content to TXR_DATA_1.SBX beside it in the same content package, and read
// back after the stock file. Replays the same way, with a key file each. The game's save layer calls these where it
// writes and reads the game data file (game/save_interface.cpp, StartFile).
// docs/car_ids.md, "Sidecar save".

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}

namespace hooks::car_sidecar {

// The game data file is about to be written from `data` (`size` bytes) to
// the guest path `path` ("TXR360:\TXR_DATA_1"): the buffer to write instead,
// a copy with the addon content taken out when there's any (the sidecar file
// written beside it), else `data`.
uint32_t BeforeWrite(guest::Guest& g, uint32_t data, uint32_t size, const char* path);

// The game data file was read into `data` (`read` of `size` bytes): the
// sidecar's content put back, when there's a sidecar file beside it.
void AfterRead(guest::Guest& g, uint32_t data, uint32_t size, uint32_t read, const char* path);

// A replay file (`size` bytes, the file "rep...") is about to be written: the
// buffer to write, a copy with its addon cars as their base cars when it has
// any; their keys go to the key file beside it.
uint32_t BeforeReplayWrite(guest::Guest& g, uint32_t data, uint32_t size, const char* path);

// A replay file was read into `data`: its key file's cars put back as this
// PC's ids. False (a notice shown) when one isn't installed or isn't the same
// car: the replay must not load (its inputs would play another car).
bool AfterReplayRead(guest::Guest& g, uint32_t data, uint32_t size, uint32_t read, const char* path);

// The garage was entered: the notice of what the last read parked (cars and
// parts it couldn't put back), once per read.
void RemindParked();

}  // namespace hooks::car_sidecar
