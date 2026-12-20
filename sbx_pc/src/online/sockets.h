// The game's Winsock and XNet calls (sockets.cpp): plain Winsock arguments,
// guest addresses for the pointers; the answer's word.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace sbx::online {

// NetState::Set (sub_82149B80): the game's net state changed, watched by the
// online layer. `caller` (the adapter's return address; 0 from native code)
// names the call in the log.
void NetStateSet(guest::Guest& g, uint32_t state, uint32_t caller = 0);

// socket (sub_82442B88)
uint32_t SocketOpen(guest::Guest& g, uint32_t family, uint32_t type, uint32_t protocol);
// closesocket (sub_82442BA0)
uint32_t SocketClose(guest::Guest& g, uint32_t socket);
// ioctlsocket (sub_82442BB0)
uint32_t SocketIoctl(guest::Guest& g, uint32_t socket, uint32_t command, uint32_t argument);
// bind (sub_82442BC8)
uint32_t SocketBind(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length);
// connect (sub_82442BE0)
uint32_t SocketConnect(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length);
// listen (sub_82442BF8)
uint32_t SocketListen(guest::Guest& g, uint32_t socket, uint32_t backlog);
// accept (sub_82442C08)
uint32_t SocketAccept(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length);
// select (sub_82442C20)
uint32_t SocketSelect(guest::Guest& g, uint32_t count, uint32_t read, uint32_t write,
                      uint32_t except, uint32_t timeout);
// recvfrom (sub_82442C40)
uint32_t SocketReceiveFrom(guest::Guest& g, uint32_t socket, uint32_t buffer, uint32_t length,
                           uint32_t flags, uint32_t from, uint32_t from_length);
// sendto (sub_82442C60)
uint32_t SocketSendTo(guest::Guest& g, uint32_t socket, uint32_t buffer, uint32_t length,
                      uint32_t flags, uint32_t to, uint32_t to_length);
// WSAGetLastError (sub_82442C80)
uint32_t SocketLastError(guest::Guest& g);
// __WSAFDIsSet (sub_82442C88)
uint32_t SocketIsSet(guest::Guest& g, uint32_t socket, uint32_t set);
// XNetXnAddrToInAddr (sub_82442C90)
uint32_t XNetXnAddrToInAddr(guest::Guest& g, uint32_t xnaddr, uint32_t xnkid, uint32_t in_addr);
// XNetXnAddrToMachineId (sub_82442CA8)
uint32_t XNetXnAddrToMachineId(guest::Guest& g, uint32_t xnaddr, uint32_t machine_id);
// XNetGetTitleXnAddr (sub_82442CB8)
uint32_t XNetGetTitleXnAddr(guest::Guest& g, uint32_t xnaddr);

}  // namespace sbx::online
