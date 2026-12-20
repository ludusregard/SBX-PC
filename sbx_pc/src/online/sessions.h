// The game's Live sessions and profile calls (sessions.cpp), by their Xbox
// names. Guest addresses for the pointers; the system's answer back.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace sbx::online {

// XUserSetContext (sub_82292918)
uint32_t UserSetContext(guest::Guest& g, uint32_t user, uint32_t id, uint32_t value,
                        uint32_t overlapped);
// XUserSetProperty (sub_822929B8)
uint32_t UserSetProperty(guest::Guest& g, uint32_t user, uint32_t id, uint32_t size, uint32_t value,
                         uint32_t overlapped);
// XSessionCreate (sub_8255BC88)
uint32_t SessionCreate(guest::Guest& g, uint32_t flags, uint32_t user, uint32_t public_slots,
                       uint32_t private_slots, uint32_t nonce, uint32_t info, uint32_t overlapped,
                       uint32_t handle_out);
// XSessionDelete (sub_8255BEB8)
uint32_t SessionDelete(guest::Guest& g, uint32_t handle, uint32_t overlapped);
// XSessionModify (sub_8255BE18)
uint32_t SessionModify(guest::Guest& g, uint32_t handle, uint32_t flags, uint32_t public_slots,
                       uint32_t private_slots, uint32_t overlapped);
// XSessionStart (sub_8255C2E0)
uint32_t SessionStart(guest::Guest& g, uint32_t handle, uint32_t flags, uint32_t overlapped);
// XSessionSearchEx (sub_8255C428)
uint32_t SessionSearch(guest::Guest& g, uint32_t procedure, uint32_t user, uint32_t max_results,
                       uint32_t users, uint32_t property_count, uint32_t context_count,
                       uint32_t properties, uint32_t contexts, uint32_t size_address,
                       uint32_t results, uint32_t overlapped);
// XUserGetSigninState (sub_82292A68)
uint32_t UserSigninState(guest::Guest& g, uint32_t user);
// XUserCheckPrivilege (sub_82292A70)
uint32_t UserCheckPrivilege(guest::Guest& g, uint32_t user, uint32_t privilege, uint32_t result);
// XUserGetXUID (sub_82292CA8)
uint32_t UserGetXuid(guest::Guest& g, uint32_t user, uint32_t xuid);
// XUserGetName (sub_82292A60)
uint32_t UserGetName(guest::Guest& g, uint32_t user, uint32_t buffer, uint32_t size);
// XUserReadProfileSettings (sub_8255CCB8)
uint32_t UserReadProfileSettings(guest::Guest& g, uint32_t title, uint32_t user, uint32_t count,
                                 uint32_t ids, uint32_t size, uint32_t results,
                                 uint32_t overlapped);

}  // namespace sbx::online
