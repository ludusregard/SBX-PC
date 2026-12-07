// The online layer: our answers to the game's Xbox Live and socket calls, on
// top of a Link (link.h). sockets.cpp: sockets and XNet; sessions.cpp:
// sessions, search, sign-in; eos_link.cpp and lan_link.cpp: the back-ends.
// Off unless online_backend is set; then every call goes to the recompiled
// code. See docs/online.md.
//
// The game calls these from more than one thread, so every entry point
// holds Lock() for its whole call.

#pragma once

#include "online/link.h"

#include <cstdint>
#include <format>
#include <mutex>
#include <string>

namespace sbx::online {

// online_backend isn't "off". Read once.
bool Enabled();

// The active link, made on first use. Only with Enabled().
Link& GetLink();

std::recursive_mutex& Lock();

// Runs the link, hands what arrived to the sockets, then refreshes the
// hosted session's advertisement.
void Pump();

// online_name, else this PC's user name, cut to a gamertag's 15 characters;
// read at every call since the gamercard can change it mid-game. The XUID
// (online-style, 0x0009...) hashes the first name used and the host name,
// so two PCs never share one.
std::string LocalName();
uint64_t LocalXuid();

// online_region: an Xbox Live country code, 0 for none.
uint32_t LocalRegion();

uint16_t LanPort();

// Fills a 36-byte XNADDR at `address` for a peer at `ip`.
void StoreXnAddr(uint8_t* base, uint32_t address, Address ip);

// online_log.
bool LogEnabled();
void WriteLog(const std::string& line);
template <typename... Args>
void Log(std::format_string<Args...> format, Args&&... args) {
  if (LogEnabled()) WriteLog(std::format(format, std::forward<Args>(args)...));
}

// sockets.cpp
void DeliverPacket(const Packet& packet);
// Streams accepted from peers: the hosted session's joined players.
int AcceptedStreamCount();
// sessions.cpp: re-advertises the hosted session if its slots changed.
void RefreshAdvertisement();
// The game's net state changed (sub_82149B80).
void OnNetState(uint32_t state);

}  // namespace sbx::online
