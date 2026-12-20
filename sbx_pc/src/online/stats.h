// The game's Live stats reads and writes, its XEnumerate and arbitration
// (stats.cpp), by their Xbox names. Guest addresses for the pointers; the system's answer
// back.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace sbx::online {

// XUserReadStats (sub_82292B00): `caller` (the adapter's return address; 0
// from native code) names the read in the log.
uint32_t UserReadStats(guest::Guest& g, uint32_t title, uint32_t user_count, uint32_t user_ids,
                       uint32_t spec_count, uint32_t specs, uint32_t size_address,
                       uint32_t results, uint32_t overlapped, uint32_t caller = 0);
// XUserCreateStatsEnumeratorByRank (sub_82292BE8) and ByXuid (sub_82292C48)
uint32_t UserCreateStatsEnumeratorByRank(guest::Guest& g, uint32_t title, uint32_t rank,
                                         uint32_t rows, uint32_t spec_count, uint32_t specs,
                                         uint32_t size_out, uint32_t handle_out);
uint32_t UserCreateStatsEnumeratorByXuid(guest::Guest& g, uint32_t title, uint64_t xuid,
                                         uint32_t rows, uint32_t spec_count, uint32_t specs,
                                         uint32_t size_out, uint32_t handle_out);
// XEnumerate (sub_82293778): the stats enumerators' handles here, the rest
// the file layer's (content enumerators).
uint32_t Enumerate(guest::Guest& g, uint32_t handle, uint32_t buffer, uint32_t size,
                   uint32_t items_out, uint32_t overlapped);
// XSessionWriteStats (sub_8255C520): `views` the XSESSION_VIEW_PROPERTIES
// list.
uint32_t SessionWriteStats(guest::Guest& g, uint32_t session, uint64_t user_id,
                           uint32_t view_count, uint32_t views, uint32_t overlapped);
// XStorageBuildServerPath (sub_8255CD70, `owner` the player's XUID) and
// ByXuid (sub_8255CE28): the path of a time record's ghost (UTF-16, `path`
// 0 for its length in characters with the terminator, at `length_address`).
// Online the path is made, so the game's upload and download go on to fail
// as requests (ghosts aren't stored anywhere yet); offline it fails, as the
// system did.
uint32_t StorageBuildServerPath(guest::Guest& g, uint64_t owner, uint32_t facility,
                                uint32_t facility_info, uint32_t info_size, uint32_t item_name,
                                uint32_t path, uint32_t length_address);
// XSessionArbitrationRegister (sub_8255C208)
uint32_t SessionArbitrationRegister(guest::Guest& g, uint32_t session, uint32_t flags,
                                    uint64_t nonce, uint32_t size_address, uint32_t results,
                                    uint32_t overlapped);

}  // namespace sbx::online
