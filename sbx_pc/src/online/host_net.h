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

// The address this PC uses toward the internet (no traffic is sent), or
// loopback if there's no network.
Address GuessLocalAddress();

// 0 when it doesn't parse.
Address ParseAddress(std::string_view text);
std::string ToString(Address address);

// For the default online name and XUID.
std::string HostName();

}  // namespace sbx::online::host
