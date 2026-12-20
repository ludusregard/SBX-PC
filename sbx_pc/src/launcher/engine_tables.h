// Engine tables: data SBX defines itself and native code reads through tables,
// for the game's numbers that were never data in the executable (tables the
// code builds on its stack, switches, immediates). TABLES.xml lists them like
// the image's tables, with Source="engine" and no <Build>: their stock values
// are here, in SBX's code, not dumped from a disc. Everything else works as for
// the image's tables (table_dump.h): the dump writes their files, mod packages
// patch them (and add rows to a growable one), the gameplay fingerprint hashes
// the ones marked Gameplay. The engine lays each one out whole in the content
// arena (system/content_arena.h), its stock rows then its added rows, and its
// readers reach them through a TableRef (game/table_refs.h).
//
// The bytes are in the Xbox layout and byte order, like the image's tables, so
// the game's typed structs read them.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace launcher {

struct EngineTable {
  std::string_view name;  // as in TABLES.xml
  uint32_t count;         // stock rows
  uint32_t stride;
  std::vector<uint8_t> (*stock)();  // count x stride bytes
};

std::span<const EngineTable> EngineTables();

// Null when SBX defines no such table.
const EngineTable* FindEngineTable(std::string_view name);

}  // namespace launcher
