// This PC's own sockets (Winsock on Windows, BSD sockets on Linux), wrapped
// just enough for the LAN link: non-blocking UDP and TCP, IPv4 only.
// Addresses and ports are in host byte order throughout.

#pragma once

#include "online/link.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sbx::online::host {

using Socket = intptr_t;
inline constexpr Socket kInvalidSocket = -1;

// Starts Winsock; harmless to call again.
bool Startup();

// WSAStartup for `version` each time it's called, as the game's network
// start-up asks: 0 or the Winsock error. Always 0 off Windows.
int StartWinsock(uint16_t version);

// Bound to `port` on every interface, broadcast enabled.
Socket OpenUdp(uint16_t port);

Socket OpenTcpListener(uint16_t port);

// Starts a non-blocking TCP connection; PollConnect says when it's done.
Socket ConnectTcp(Address to, uint16_t port);

enum class ConnectState { kPending, kConnected, kFailed };
ConnectState PollConnect(Socket socket);

// A connection waiting on `listener`, or kInvalidSocket.
Socket Accept(Socket listener, Address& from);

// Returns false only on a hard error (a full buffer just drops the packet).
bool SendTo(Socket socket, Address to, uint16_t port, const void* data, size_t size);

// Bytes received (> 0), or -1 when nothing is waiting.
int RecvFrom(Socket socket, void* buffer, size_t size, Address& from, uint16_t& port);

// Bytes sent (0 when the buffer is full), or -1 when the connection failed.
int Send(Socket socket, const void* data, size_t size);

// Bytes received (> 0), 0 when the peer closed, -1 when nothing is waiting,
// -2 when the connection failed.
int Recv(Socket socket, void* buffer, size_t size);

void Close(Socket socket);

// --- Plain sockets for the game's own socket calls with online off ---
// (online/offline_answers.cpp.) Nothing is set on them: each call hands the
// game's values to this PC's call of the same name and returns its answer
// (-1 or kInvalidSocket on failure). Addresses are this PC's sockaddr bytes
// (16: the family as a host u16, then the port and address).

Socket PlainSocket(int family, int type, int protocol);
int PlainClose(Socket socket);
// ioctlsocket (ioctl off Windows) with `command` as given and `argument`
// handed on as it is.
int PlainControl(Socket socket, uint32_t command, void* argument);
int PlainBind(Socket socket, const void* address, int length);
int PlainConnect(Socket socket, const void* address, int length);
int PlainListen(Socket socket, int backlog);
// `address` 16 bytes; `length` set to the length this PC gave.
Socket PlainAccept(Socket socket, void* address, int* length);
// `from` 16 bytes; `from_length` set to the length this PC gave.
int PlainRecvFrom(Socket socket, void* buffer, uint32_t size, uint32_t flags, void* from,
                  int* from_length);
int PlainSendTo(Socket socket, const void* data, uint32_t size, uint32_t flags, const void* to,
                int to_length);

// A socket set for PlainSelect: `ready` comes back for each socket in it.
// A kInvalidSocket entry is left out of the call and never ready.
struct SocketList {
  uint32_t count = 0;
  Socket sockets[64];
  bool ready[64];
};
// select over the lists given (nullptr for none) with `count` as the first
// argument, as given; `timeout` seconds and microseconds, or nullptr to wait.
int PlainSelect(int count, SocketList* read, SocketList* write, SocketList* except,
                const int32_t* timeout);

// The last socket error: WSAGetLastError on Windows, 0 elsewhere.
int PlainError();

// --- The game's socket arguments (online/offline_answers.cpp) ---
// The game's sockaddr is 16 bytes as the Xbox's Winsock takes them: the
// family (big-endian), the port and address in network order, 8 zeros.
// `fixed` is online_socket_fixes: off keeps the answers SBX gave before
// (ReXGlue's), which system link with online off never worked with.

// sendto's address in this PC's sockaddr layout. Not fixed: the port's and
// address's values are copied in this PC's byte order, so on a little-endian
// PC they go out byte-swapped (port 1000 as 59395, 192.168.0.1 as
// 1.0.168.192).
void SendAddress(const uint8_t game[16], uint8_t out[16], bool fixed);

// recvfrom's sender (this PC's sockaddr) in the game's layout, the last 8
// bytes zero. Not fixed: the port's bytes are read in this PC's byte order,
// so on a little-endian PC the game sees it byte-swapped.
void StoreSender(const uint8_t sender[16], uint8_t game[16], bool fixed);

// The Xbox's ioctlsocket commands (Winsock's values).
inline constexpr uint32_t kXboxNonBlocking = 0x8004667E;  // FIONBIO
inline constexpr uint32_t kXboxBytesWaiting = 0x4004667F;  // FIONREAD

// ioctlsocket with the game's command and argument (a big-endian word): 0,
// or -1 with an error for PlainWinsockError. Fixed: FIONBIO and FIONREAD as
// this PC's, the argument read and written big-endian, any other command
// fails (WSAEINVAL). Not fixed: PlainControl, the command and argument handed
// on as they are (on Linux both commands fail; on Windows FIONREAD's count
// comes back byte-swapped).
int GameControl(Socket socket, uint32_t command, uint8_t* argument, bool fixed);

// select's first argument for these lists. Fixed: the highest socket plus
// one (Winsock ignores it, as the Xbox's does). Not fixed: the game's count
// as given; on Linux the sockets at or above it aren't checked and stay in
// their sets, so they come back ready (all of them for the game's 0).
int SelectCount(int game_count, const SocketList* read, const SocketList* write,
                const SocketList* except, bool fixed);

// The last socket error as a Winsock code: WSAGetLastError on Windows, errno
// mapped elsewhere (would-block and in-progress as WSAEWOULDBLOCK).
int PlainWinsockError();

// The address this PC uses toward the internet (no traffic is sent), or
// loopback if there's no network.
Address GuessLocalAddress();

// 0 when it doesn't parse.
Address ParseAddress(std::string_view text);
std::string ToString(Address address);

// For the default online name and XUID.
std::string HostName();

}  // namespace sbx::online::host
