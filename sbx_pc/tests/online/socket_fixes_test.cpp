// online_socket_fixes on loopback: two of the game's datagram sockets made
// and used through the steps online/offline_answers.cpp takes for the game's
// calls (host_net.h's), with the fixes on and off. On: the datagram arrives,
// the sender's port and address read back as sent, FIONBIO and FIONREAD
// work and select reports only the socket with data. Off: the answers SBX
// gave before (checked against copies of the old code).
//
//   clang++ -std=c++20 -I sbx_pc/src sbx_pc/tests/online/socket_fixes_test.cpp \
//       sbx_pc/src/online/host_net.cpp -o socket_fixes_test && ./socket_fixes_test

#include "online/host_net.h"

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif

namespace host = sbx::online::host;

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failures;
}

// The game's sockaddr: family 2 and the port and address big-endian.
void GameAddress(uint8_t out[16], uint16_t port, uint32_t address) {
  std::memset(out, 0, 16);
  out[1] = 2;
  out[2] = uint8_t(port >> 8);
  out[3] = uint8_t(port);
  for (int i = 0; i < 4; ++i) out[4 + i] = uint8_t(address >> (24 - 8 * i));
}

uint16_t GamePort(const uint8_t game[16]) { return uint16_t(game[2] << 8 | game[3]); }
uint32_t GameIp(const uint8_t game[16]) {
  return uint32_t(game[4]) << 24 | uint32_t(game[5]) << 16 | uint32_t(game[6]) << 8 | game[7];
}

// bind's address, as offline_answers.cpp's BindAddress makes it.
void BindAddress(const uint8_t game[16], uint8_t out[16]) {
  std::memset(out, 0, 16);
  const uint16_t family = uint16_t(game[0] << 8 | game[1]);
  std::memcpy(out, &family, 2);
  std::memcpy(out + 2, game + 2, 6);
}

// The old sendto address and recvfrom sender (before online_socket_fixes).
void OldSendAddress(const uint8_t game[16], uint8_t out[16]) {
  std::memset(out, 0, 16);
  const uint16_t family = uint16_t(game[0] << 8 | game[1]);
  const uint16_t port = GamePort(game);
  const uint32_t ip = GameIp(game);
  std::memcpy(out, &family, 2);
  std::memcpy(out + 2, &port, 2);
  std::memcpy(out + 4, &ip, 4);
}
void OldStoreSender(const uint8_t sender[16], uint8_t game[16]) {
  uint16_t family, port;
  std::memcpy(&family, sender, 2);
  std::memcpy(&port, sender + 2, 2);
  game[0] = uint8_t(family >> 8);
  game[1] = uint8_t(family);
  game[2] = uint8_t(port >> 8);
  game[3] = uint8_t(port);
  std::memcpy(game + 4, sender + 4, 4);
  std::memset(game + 8, 0, 8);
}

uint32_t Big32(const uint8_t* b) {
  return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
}

void Run(bool fixed) {
  std::printf("online_socket_fixes = %s\n", fixed ? "true" : "false");
  constexpr uint32_t kLoopback = 0x7F000001;
  const uint16_t port_a = fixed ? 47100 : 47110;
  const uint16_t port_b = fixed ? 47101 : 47111;
  // socket(AF_INET, SOCK_DGRAM, VDP): VDP is UDP here.
  const host::Socket a = host::PlainSocket(2, 2, 17);
  const host::Socket b = host::PlainSocket(2, 2, 17);
  Check(a != host::kInvalidSocket && b != host::kInvalidSocket, "two datagram sockets");
  uint8_t game[16], native[16];
  GameAddress(game, port_a, kLoopback);
  BindAddress(game, native);
  Check(host::PlainBind(a, native, 16) == 0, "bind A");
  GameAddress(game, port_b, kLoopback);
  BindAddress(game, native);
  Check(host::PlainBind(b, native, 16) == 0, "bind B");

  // ioctlsocket(FIONBIO, 1): the argument a big-endian word.
  uint8_t one[4] = {0, 0, 0, 1};
  const int nonblocking_a = host::GameControl(a, host::kXboxNonBlocking, one, fixed);
  const int nonblocking_b = host::GameControl(b, host::kXboxNonBlocking, one, fixed);
#if defined(_WIN32)
  const bool control_works = true;
#else
  const bool control_works = fixed;
#endif
  Check((nonblocking_a == 0 && nonblocking_b == 0) == control_works,
        control_works ? "FIONBIO works" : "FIONBIO fails (as before)");

  // select on B with the game's count (0) before anything is sent.
  host::SocketList read;
  read.count = 1;
  read.sockets[0] = b;
  int32_t no_wait[2] = {0, 0};
  int count = host::SelectCount(0, &read, nullptr, nullptr, fixed);
  int ready = host::PlainSelect(count, &read, nullptr, nullptr, no_wait);
#if defined(_WIN32)
  const bool empty_ready = false;
#else
  const bool empty_ready = !fixed;
#endif
  Check(read.ready[0] == empty_ready,
        empty_ready ? "select(0): B reported ready with nothing waiting (as before)"
                    : "select(0): B not ready with nothing waiting");
  std::printf("        select returned %d\n", ready);

  // A sends to B at 127.0.0.1.
  GameAddress(game, port_b, kLoopback);
  host::SendAddress(game, native, fixed);
  if (!fixed) {
    uint8_t old[16];
    OldSendAddress(game, old);
    Check(std::memcmp(old, native, 16) == 0, "sendto address as the old code made it");
  }
  const char message[] = "race state";
  const int sent = host::PlainSendTo(a, message, sizeof(message), 0, native, 16);
  std::printf("        sendto returned %d (to %u.%u.%u.%u port %u on the wire)\n", sent,
              native[4], native[5], native[6], native[7], unsigned(native[2] << 8 | native[3]));
  if (fixed) {
    Check(sent == int(sizeof(message)), "sendto sent it to 127.0.0.1");
  }

  // Give loopback a moment: select with a short wait (blocking B when the
  // old FIONBIO failed would hang recvfrom, so it's only read when ready).
  int32_t short_wait[2] = {0, 200000};
  read.count = 1;
  read.sockets[0] = b;
  count = host::SelectCount(0, &read, nullptr, nullptr, fixed);
  ready = host::PlainSelect(count, &read, nullptr, nullptr, short_wait);
  if (fixed) {
    Check(ready == 1 && read.ready[0], "select: B ready with the datagram");
    uint8_t waiting[4] = {};
    Check(host::GameControl(b, host::kXboxBytesWaiting, waiting, fixed) == 0 &&
              Big32(waiting) == sizeof(message),
          "FIONREAD: the datagram's size, big-endian");
  }

  bool received_it = false;
  if (fixed || control_works) {
    char buffer[64] = {};
    uint8_t sender[16] = {};
    int sender_length = 0;
    const int received = host::PlainRecvFrom(b, buffer, sizeof(buffer), 0, sender, &sender_length);
    received_it = received == int(sizeof(message)) && std::strcmp(buffer, message) == 0;
    uint8_t from[16];
    host::StoreSender(sender, from, fixed);
    if (fixed) {
      Check(received_it, "recvfrom: B got A's datagram");
      Check(GamePort(from) == port_a && GameIp(from) == kLoopback,
            "recvfrom: sender port and address as A's");
    } else {
      uint8_t old[16];
      OldStoreSender(sender, old);
      Check(std::memcmp(old, from, 16) == 0, "recvfrom sender as the old code stored it");
      std::printf("        sender port read back: %u (A's is %u)\n", GamePort(from), port_a);
    }
    if (fixed) {
      // Nothing more waiting: WSAEWOULDBLOCK.
      const int again = host::PlainRecvFrom(b, buffer, sizeof(buffer), 0, sender, &sender_length);
      Check(again == -1 && host::PlainWinsockError() == 10035, "recvfrom again: WSAEWOULDBLOCK");
    }
  }
  if (!fixed) {
    Check(!received_it, "the datagram doesn't arrive (as before: the port and address swapped)");
    // recvfrom's sender as before: a datagram sent to B's right address,
    // read once select says it's there (B may still block).
    GameAddress(game, port_b, kLoopback);
    host::SendAddress(game, native, true);
    host::PlainSendTo(a, message, sizeof(message), 0, native, 16);
    read.count = 1;
    read.sockets[0] = b;
    ready = host::PlainSelect(host::SelectCount(0, &read, nullptr, nullptr, true), &read, nullptr,
                              nullptr, short_wait);
    if (ready == 1) {
      char buffer[64] = {};
      uint8_t sender[16] = {};
      int sender_length = 0;
      host::PlainRecvFrom(b, buffer, sizeof(buffer), 0, sender, &sender_length);
      uint8_t from[16], old[16];
      host::StoreSender(sender, from, fixed);
      OldStoreSender(sender, old);
      Check(std::memcmp(old, from, 16) == 0, "recvfrom sender as the old code stored it");
      Check(GamePort(from) == uint16_t(port_a >> 8 | port_a << 8) && GameIp(from) == kLoopback,
            "recvfrom: sender port byte-swapped, address right (as before)");
    } else {
      Check(false, "the second datagram arrives");
    }
  }

  if (fixed) {
    uint8_t unused[4] = {};
    Check(host::GameControl(a, 0x12345678, unused, fixed) == -1 && host::PlainWinsockError() == 10022,
          "an unknown ioctl command: WSAEINVAL");
  }
  host::PlainClose(a);
  host::PlainClose(b);
}

}  // namespace

int main() {
  host::Startup();
  Run(true);
  Run(false);
  std::printf("%s (%d failed)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
  return g_failures == 0 ? 0 : 1;
}
