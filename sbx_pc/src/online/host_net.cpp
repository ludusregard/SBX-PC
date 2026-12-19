// This PC's own sockets: see host_net.h.

#include "online/host_net.h"

#include <algorithm>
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
#include <sys/ioctl.h>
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

int StartWinsock(uint16_t version) {
#if defined(_WIN32)
  WSADATA data;
  return WSAStartup(version, &data);
#else
  (void)version;
  return 0;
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

Socket PlainSocket(int family, int type, int protocol) {
  const NativeSocket s = socket(family, type, protocol);
#if defined(_WIN32)
  if (s == INVALID_SOCKET) return kInvalidSocket;
#else
  if (s < 0) return kInvalidSocket;
#endif
  return Socket(s);
}

int PlainClose(Socket socket) {
#if defined(_WIN32)
  return closesocket(Native(socket));
#else
  return close(Native(socket));
#endif
}

int PlainControl(Socket socket, uint32_t command, void* argument) {
#if defined(_WIN32)
  return ioctlsocket(Native(socket), long(command), static_cast<u_long*>(argument));
#else
  return ioctl(Native(socket), static_cast<unsigned long>(command), argument);
#endif
}

int PlainBind(Socket socket, const void* address, int length) {
  return bind(Native(socket), static_cast<const sockaddr*>(address), length);
}

int PlainConnect(Socket socket, const void* address, int length) {
  return connect(Native(socket), static_cast<const sockaddr*>(address), length);
}

int PlainListen(Socket socket, int backlog) { return listen(Native(socket), backlog); }

Socket PlainAccept(Socket socket, void* address, int* length) {
  socklen_t size = sizeof(sockaddr);
  const NativeSocket s = accept(Native(socket), static_cast<sockaddr*>(address), &size);
  *length = int(size);
#if defined(_WIN32)
  if (s == INVALID_SOCKET) return kInvalidSocket;
#else
  if (s < 0) return kInvalidSocket;
#endif
  return Socket(s);
}

int PlainRecvFrom(Socket socket, void* buffer, uint32_t size, uint32_t flags, void* from,
                  int* from_length) {
  socklen_t from_size = sizeof(sockaddr_in);
#if defined(_WIN32)
  const int received = recvfrom(Native(socket), static_cast<char*>(buffer), int(size), int(flags),
                                static_cast<sockaddr*>(from), &from_size);
#else
  const int received = int(recvfrom(Native(socket), buffer, size, int(flags),
                                    static_cast<sockaddr*>(from), &from_size));
#endif
  *from_length = int(from_size);
  return received;
}

int PlainSendTo(Socket socket, const void* data, uint32_t size, uint32_t flags, const void* to,
                int to_length) {
#if defined(_WIN32)
  return sendto(Native(socket), static_cast<const char*>(data), int(size), int(flags),
                static_cast<const sockaddr*>(to), to_length);
#else
  return int(sendto(Native(socket), data, size, int(flags), static_cast<const sockaddr*>(to),
                    socklen_t(to_length)));
#endif
}

int PlainSelect(int count, SocketList* read, SocketList* write, SocketList* except,
                const int32_t* timeout) {
  SocketList* lists[3] = {read, write, except};
  fd_set sets[3];
  for (int i = 0; i < 3; ++i) {
    FD_ZERO(&sets[i]);
    if (!lists[i]) continue;
    for (uint32_t k = 0; k < lists[i]->count; ++k) {
      if (lists[i]->sockets[k] != kInvalidSocket) FD_SET(Native(lists[i]->sockets[k]), &sets[i]);
    }
  }
  timeval wait{};
  if (timeout) {
    wait.tv_sec = timeout[0];
    wait.tv_usec = timeout[1];
  }
  const int ready = select(count, read ? &sets[0] : nullptr, write ? &sets[1] : nullptr,
                           except ? &sets[2] : nullptr, timeout ? &wait : nullptr);
  for (int i = 0; i < 3; ++i) {
    if (!lists[i]) continue;
    for (uint32_t k = 0; k < lists[i]->count; ++k) {
      const Socket s = lists[i]->sockets[k];
      lists[i]->ready[k] = s != kInvalidSocket && FD_ISSET(Native(s), &sets[i]);
    }
  }
  return ready;
}

int PlainError() {
#if defined(_WIN32)
  return WSAGetLastError();
#else
  return 0;
#endif
}

namespace {

uint16_t LoadBig16(const uint8_t* bytes) { return uint16_t(bytes[0] << 8 | bytes[1]); }

uint32_t LoadBig32(const uint8_t* bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

void StoreBig16(uint8_t* bytes, uint16_t value) {
  bytes[0] = uint8_t(value >> 8);
  bytes[1] = uint8_t(value);
}

void StoreBig32(uint8_t* bytes, uint32_t value) {
  StoreBig16(bytes, uint16_t(value >> 16));
  StoreBig16(bytes + 2, uint16_t(value));
}

#if !defined(_WIN32)
// Winsock's codes for this PC's errno values.
int WinsockCode(int error) {
  switch (error) {
    case EWOULDBLOCK:
#if EAGAIN != EWOULDBLOCK
    case EAGAIN:
#endif
    case EINPROGRESS: return 10035;   // WSAEWOULDBLOCK (a connection on its way too)
    case EINTR: return 10004;         // WSAEINTR
    case EBADF: return 10009;         // WSAEBADF
    case EACCES: return 10013;        // WSAEACCES
    case EFAULT: return 10014;        // WSAEFAULT
    case EINVAL: return 10022;        // WSAEINVAL
    case EMFILE: return 10024;        // WSAEMFILE
    case EALREADY: return 10037;      // WSAEALREADY
    case ENOTSOCK: return 10038;      // WSAENOTSOCK
    case EDESTADDRREQ: return 10039;  // WSAEDESTADDRREQ
    case EMSGSIZE: return 10040;      // WSAEMSGSIZE
    case EOPNOTSUPP: return 10045;    // WSAEOPNOTSUPP
    case EAFNOSUPPORT: return 10047;  // WSAEAFNOSUPPORT
    case EADDRINUSE: return 10048;    // WSAEADDRINUSE
    case EADDRNOTAVAIL: return 10049; // WSAEADDRNOTAVAIL
    case ENETDOWN: return 10050;      // WSAENETDOWN
    case ENETUNREACH: return 10051;   // WSAENETUNREACH
    case ECONNABORTED: return 10053;  // WSAECONNABORTED
    case ECONNRESET: return 10054;    // WSAECONNRESET
    case ENOBUFS: return 10055;       // WSAENOBUFS
    case EISCONN: return 10056;       // WSAEISCONN
    case ENOTCONN: return 10057;      // WSAENOTCONN
    case ETIMEDOUT: return 10060;     // WSAETIMEDOUT
    case ECONNREFUSED: return 10061;  // WSAECONNREFUSED
    case EHOSTUNREACH: return 10065;  // WSAEHOSTUNREACH
    default: return 10022;            // WSAEINVAL
  }
}
#endif

}  // namespace

void SendAddress(const uint8_t game[16], uint8_t out[16], bool fixed) {
  std::memset(out, 0, 16);
  const uint16_t family = LoadBig16(game);
  std::memcpy(out, &family, 2);
  if (fixed) {
    std::memcpy(out + 2, game + 2, 6);  // network order already
    return;
  }
  const uint16_t port = LoadBig16(game + 2);
  const uint32_t address = LoadBig32(game + 4);
  std::memcpy(out + 2, &port, 2);
  std::memcpy(out + 4, &address, 4);
}

void StoreSender(const uint8_t sender[16], uint8_t game[16], bool fixed) {
  uint16_t family;
  std::memcpy(&family, sender, 2);
  StoreBig16(game, family);
  if (fixed) {
    std::memcpy(game + 2, sender + 2, 2);
  } else {
    uint16_t port;
    std::memcpy(&port, sender + 2, 2);
    StoreBig16(game + 2, port);
  }
  std::memcpy(game + 4, sender + 4, 4);
  std::memset(game + 8, 0, 8);
}

int GameControl(Socket socket, uint32_t command, uint8_t* argument, bool fixed) {
  if (!fixed) {
    return PlainControl(socket, command, argument);
  }
#if defined(_WIN32)
  if (command != kXboxNonBlocking && command != kXboxBytesWaiting) {
    WSASetLastError(WSAEINVAL);
    return -1;
  }
  if (argument == nullptr) {
    WSASetLastError(WSAEFAULT);
    return -1;
  }
  u_long value = LoadBig32(argument);
  if (ioctlsocket(Native(socket), long(command), &value) != 0) {
    return -1;
  }
  if (command == kXboxBytesWaiting) {
    StoreBig32(argument, uint32_t(value));
  }
  return 0;
#else
  if (command != kXboxNonBlocking && command != kXboxBytesWaiting) {
    errno = EINVAL;
    return -1;
  }
  if (argument == nullptr) {
    errno = EFAULT;
    return -1;
  }
  if (command == kXboxNonBlocking) {
    int on = LoadBig32(argument) != 0 ? 1 : 0;
    return ioctl(Native(socket), FIONBIO, &on) == 0 ? 0 : -1;
  }
  int waiting = 0;
  if (ioctl(Native(socket), FIONREAD, &waiting) != 0) {
    return -1;
  }
  StoreBig32(argument, uint32_t(waiting));
  return 0;
#endif
}

int SelectCount(int game_count, const SocketList* read, const SocketList* write,
                const SocketList* except, bool fixed) {
  if (!fixed) {
    return game_count;
  }
  int count = 0;
  for (const SocketList* list : {read, write, except}) {
    if (list == nullptr) continue;
    for (uint32_t k = 0; k < list->count; ++k) {
      if (list->sockets[k] != kInvalidSocket) {
        count = std::max(count, int(Native(list->sockets[k])) + 1);
      }
    }
  }
  return count;
}

int PlainWinsockError() {
#if defined(_WIN32)
  return WSAGetLastError();
#else
  return WinsockCode(errno);
#endif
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
