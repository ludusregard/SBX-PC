// The file layer's objects (file_layer.cpp) for native callers. Files and
// paths live on the callers' guest stacks, so they go by address.

#pragma once

#include "game/guest_types.h"

namespace game {

// GameFile::GameFile and ~GameFile (sub_820A69B8, sub_820A69F8).
void GameFileConstruct(uint32_t file);
void GameFileDestruct(uint32_t file);
// GameFile::OpenRead by name (sub_820A6A70): mode passed on to File::OpenRead.
bool GameFileOpenRead(guest::Guest& g, uint32_t file, uint32_t name, uint32_t mode);

// File::Close, Seek and Read (sub_82572250, sub_825722A0, sub_82572370).
// Seek: the distance's and origin's words; true when moved. Read: the bytes
// read.
void FileClose(guest::Guest& g, uint32_t file);
bool FileSeek(guest::Guest& g, uint32_t file, const guest::u32_be* distance,
              const guest::u32_be* from);
uint32_t FileRead(guest::Guest& g, uint32_t file, uint32_t buffer, const guest::u32_be* length);

// GamePath::GamePath, also its destructor (sub_820A6B98).
void GamePathConstruct(uint32_t path);
// GamePath::SetGame (sub_820A6BA8): the path's text.
uint32_t GamePathSetGame(guest::Guest& g, uint32_t path, uint32_t name);

}  // namespace game
