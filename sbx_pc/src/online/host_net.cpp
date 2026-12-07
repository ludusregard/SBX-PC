// This PC's own sockets: see host_net.h.

#include "online/host_net.h"

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace sbx::online::host {

namespace {

#if defined(_WIN32)
using NativeSocket = SOCKET;
bool WouldBlock() {
  const int error = WSAGetLastError();
  return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}
void CloseNative(NativeSocket s) { closesocket(s); }
#else
using NativeSocket = int;
bool WouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS; }
void CloseNative(NativeSocket s) { close(s); }
#endif

NativeSocket Native(Socket s) { return NativeSocket(s); }

bool SetNonBlocking(NativeSocket s) {
#if defined(_WIN32)
  u_long on = 1;
  return ioctlsocket(s, FIONBIO, &on) == 0;
#else
  const int flags = fcntl(s, F_GETFL, 0);
  return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

void SetOption(NativeSocket s, int level, int name, int value) {
  setsockopt(s, level, name, reinterpret_cast<const char*>(&value), sizeof(value));
}

sockaddr_in MakeAddress(Address address, uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(address);
  return a;
}

Socket Open(int type, uint16_t port) {
  NativeSocket s = socket(AF_INET, type, type == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);
#if defined(_WIN32)
  if (s == INVALID_SOCKET) return kInvalidSocket;
#else
  if (s < 0) return kInvalidSocket;
#endif
  SetOption(s, SOL_SOCKET, SO_REUSEADDR, 1);
  if (type == SOCK_DGRAM) SetOption(s, SOL_SOCKET, SO_BROADCAST, 1);
  if (!SetNonBlocking(s)) {
    CloseNative(s);
    return kInvalidSocket;
  }
  if (port != 0) {
    const sockaddr_in a = MakeAddress(INADDR_ANY, port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) != 0) {
      CloseNative(s);
      return kInvalidSocket;
    }
  }
  return Socket(s);
}

}  // namespace

bool Startup() {
#if defined(_WIN32)
  static const bool started = [] {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return started;
#else
  return true;
#endif
}

Socket OpenUdp(uint16_t port) { return Open(SOCK_DGRAM, port); }

Socket OpenTcpListener(uint16_t port) {
  const Socket s = Open(SOCK_STREAM, port);
  if (s == kInvalidSocket) return s;
  if (listen(Native(s), 8) != 0) {
    Close(s);
    return kInvalidSocket;
  }
  return s;
}

Socket ConnectTcp(Address to, uint16_t port) {
  const Socket s = Open(SOCK_STREAM, 0);
  if (s == kInvalidSocket) return s;
  SetOption(Native(s), IPPROTO_TCP, TCP_NODELAY, 1);
  const sockaddr_in a = MakeAddress(to, port);
  if (connect(Native(s), reinterpret_cast<const sockaddr*>(&a), sizeof(a)) != 0 &&
      !WouldBlock()) {
    Close(s);
    return kInvalidSocket;
  }
  return s;
}

ConnectState PollConnect(Socket socket) {
  const NativeSocket s = Native(socket);
  fd_set writable, failed;
  FD_ZERO(&writable);
  FD_ZERO(&failed);
  FD_SET(s, &writable);
  FD_SET(s, &failed);
  timeval no_wait{};
  if (select(int(s) + 1, nullptr, &writable, &failed, &no_wait) <= 0) {
    return ConnectState::kPending;
  }
  if (FD_ISSET(s, &failed)) return ConnectState::kFailed;
  int error = 0;
  socklen_t size = sizeof(error);
  getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
  return error == 0 ? ConnectState::kConnected : ConnectState::kFailed;
}

Socket Accept(Socket listener, Address& from) {
  sockaddr_in a{};
  socklen_t size = sizeof(a);
  const NativeSocket s = accept(Native(listener), reinterpret_cast<sockaddr*>(&a), &size);
#if defined(_WIN32)
  if (s == INVALID_SOCKET) return kInvalidSocket;
#else
  if (s < 0) return kInvalidSocket;
#endif
  SetNonBlocking(s);
  SetOption(s, IPPROTO_TCP, TCP_NODELAY, 1);
  from = ntohl(a.sin_addr.s_addr);
  return Socket(s);
}

bool SendTo(Socket socket, Address to, uint16_t port, const void* data, size_t size) {
  const sockaddr_in a = MakeAddress(to, port);
  const auto sent = sendto(Native(socket), static_cast<const char*>(data), int(size), 0,
                           reinterpret_cast<const sockaddr*>(&a), sizeof(a));
  return sent >= 0 || WouldBlock();
}

int RecvFrom(Socket socket, void* buffer, size_t size, Address& from, uint16_t& port) {
  sockaddr_in a{};
  socklen_t a_size = sizeof(a);
  const auto received = recvfrom(Native(socket), static_cast<char*>(buffer), int(size), 0,
                                 reinterpret_cast<sockaddr*>(&a), &a_size);
  if (received <= 0) return -1;  // nothing waiting (or an ICMP error on Windows)
  from = ntohl(a.sin_addr.s_addr);
  port = ntohs(a.sin_port);
  return int(received);
}

int Send(Socket socket, const void* data, size_t size) {
#if defined(_WIN32)
  const int flags = 0;
#else
  const int flags = MSG_NOSIGNAL;
#endif
  const auto sent = send(Native(socket), static_cast<const char*>(data), int(size), flags);
  if (sent >= 0) return int(sent);
  return WouldBlock() ? 0 : -1;
}

int Recv(Socket socket, void* buffer, size_t size) {
  const auto received = recv(Native(socket), static_cast<char*>(buffer), int(size), 0);
  if (received > 0) return int(received);
  if (received == 0) return 0;
  return WouldBlock() ? -1 : -2;
}

void Close(Socket socket) {
  if (socket != kInvalidSocket) CloseNative(Native(socket));
}

Address GuessLocalAddress() {
  // A UDP socket "connected" to a public address picks the interface with
  // the default route; nothing is sent.
  const Socket s = Open(SOCK_DGRAM, 0);
  if (s == kInvalidSocket) return kLoopback;
  const sockaddr_in public_address = MakeAddress(0x08080808, 53);
  Address local = kLoopback;
  if (connect(Native(s), reinterpret_cast<const sockaddr*>(&public_address),
              sizeof(public_address)) == 0) {
    sockaddr_in a{};
    socklen_t size = sizeof(a);
    if (getsockname(Native(s), reinterpret_cast<sockaddr*>(&a), &size) == 0 &&
        a.sin_addr.s_addr != 0) {
      local = ntohl(a.sin_addr.s_addr);
    }
  }
  Close(s);
  return local;
}

Address ParseAddress(std::string_view text) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  char tail = 0;
  const std::string s(text);
  if (std::sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 ||
      b > 255 || c > 255 || d > 255) {
    return 0;
  }
  return (a << 24) | (b << 16) | (c << 8) | d;
}

std::string ToString(Address address) {
  char text[16];
  std::snprintf(text, sizeof(text), "%u.%u.%u.%u", address >> 24, (address >> 16) & 255,
                (address >> 8) & 255, address & 255);
  return text;
}

std::string HostName() {
  Startup();
  char name[256] = {};
  if (gethostname(name, sizeof(name) - 1) != 0) return "";
  return name;
}

}  // namespace sbx::online::host
