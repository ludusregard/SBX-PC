// The game's Live sessions and profile calls. The system answers every
// session call with "success" and fills nothing in (offline_answers.h: the
// request completed the way the game waits for it), and we fill in what Live
// would have. Sessions without matchmaking or a peer network,
// the stats-only time-record path, are left alone.
//
// The profile calls answer as signed in to Live: the online menus and the
// stats code want XUserGetSigninState 2 (the local profile is 1), and
// XUserCheckPrivilege refuses local profiles.
//
// What the system answers underneath (and alone with online off) is
// offline_answers.cpp's.

#include "online/sessions.h"

#include "online/host_net.h"
#include "online/offline_answers.h"
#include "online/online.h"
#include "online/tick_sync.h"

#include "guest.h"
#include "subtick/game_messages.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <random>
#include <string>
#include <vector>

namespace sbx::online {

namespace {

// XSESSION_CREATE flags.
constexpr uint32_t kCreateHost = 0x01;
constexpr uint32_t kCreateMatchmaking = 0x08;
constexpr uint32_t kCreatePeerNetwork = 0x20;

// X_CONTEXT_GAME_TYPE (ranked or standard) and X_CONTEXT_GAME_MODE: Live
// matchmaking always matches on these.
constexpr uint32_t kContextGameType = 0x800A;
constexpr uint32_t kContextGameMode = 0x800B;

constexpr uint32_t kIoPending = 997;  // ERROR_IO_PENDING: started with an XOVERLAPPED

constexpr uint32_t kSearchResultSize = 92;  // XSESSION_SEARCHRESULT
constexpr uint32_t kPropertySize = 24;      // XUSER_PROPERTY
constexpr uint32_t kContextSize = 8;        // XUSER_CONTEXT

struct LocalSession {
  uint32_t handle = 0;
  bool host = false;
  bool started = false;
  bool listed = false;           // the link is advertising it now
  bool host_in_private = false;  // the host takes a private slot when there is one
  bool changed = false;          // the advertisement needs sending
  std::chrono::steady_clock::time_point last_sent{};
  SessionAd ad;  // for a hosted session
};

std::vector<SessionContext> g_user_contexts;
std::vector<SessionProperty> g_user_properties;
std::vector<LocalSession> g_sessions;
uint32_t g_net_state = 0;  // the game's net state (0x826B6574), from OnNetState

// Net states: 4102 race start, 4103 race, 4104 finish. 4107 is the lobby
// after a race, where the host can start a rematch (4107 -> 4102) without a
// new XSessionStart.
bool Racing() { return g_net_state >= 4102 && g_net_state <= 4104; }


bool Succeeded(uint32_t result) { return result == 0 || result == kIoPending; }

std::mt19937_64& Random() {
  static std::mt19937_64 random{std::random_device{}()};
  return random;
}

void RandomBytes(uint8_t* out, size_t size) {
  for (size_t i = 0; i < size; ++i) out[i] = uint8_t(Random()());
}

LocalSession* FindSession(uint32_t handle) {
  for (auto& s : g_sessions) {
    if (s.handle == handle) return &s;
  }
  return nullptr;
}

const SessionContext* FindContext(const std::vector<SessionContext>& list, uint32_t id) {
  for (const auto& c : list) {
    if (c.id == id) return &c;
  }
  return nullptr;
}

void SetContext(std::vector<SessionContext>& list, uint32_t id, uint32_t value) {
  for (auto& c : list) {
    if (c.id == id) {
      c.value = value;
      return;
    }
  }
  list.push_back({id, value});
}

void StoreBytes(uint8_t* base, uint32_t address, const uint8_t* bytes, size_t size) {
  for (size_t i = 0; i < size; ++i) guest::StoreU8(base, address + uint32_t(i), bytes[i]);
}

void LoadBytes(uint8_t* base, uint32_t address, uint8_t* bytes, size_t size) {
  for (size_t i = 0; i < size; ++i) bytes[i] = guest::LoadU8(base, address + uint32_t(i));
}

// The session's ID and key, and the host's XNADDR, as an XSESSION_INFO
// (sessionID[8], hostAddress XNADDR[36], keyExchangeKey[16]).
void StoreSessionInfo(uint8_t* base, uint32_t address, const SessionAd& ad) {
  StoreBytes(base, address, ad.id, 8);
  StoreXnAddr(base, address + 8, ad.host);
  StoreBytes(base, address + 44, ad.key, 16);
}

// Why a found session doesn't match the search, empty when it matches.
std::string Mismatch(const SessionAd& ad, const std::vector<SessionContext>& search_contexts,
                     const std::vector<SessionProperty>& search_properties) {
  if (ad.filled_public >= ad.max_public) {
    return std::format("full ({} of {} public slots)", ad.filled_public, ad.max_public);
  }
  for (const uint32_t id : {kContextGameType, kContextGameMode}) {
    const SessionContext* mine = FindContext(g_user_contexts, id);
    const SessionContext* theirs = FindContext(ad.contexts, id);
    if (mine && theirs && mine->value != theirs->value) {
      return std::format("context {:#x} is {} there, {} here", id, theirs->value, mine->value);
    }
  }
  for (const auto& wanted : search_contexts) {
    const SessionContext* theirs = FindContext(ad.contexts, wanted.id);
    if (theirs && theirs->value != wanted.value) {
      return std::format("context {:#x} is {}, the search wants {}", wanted.id, theirs->value,
                         wanted.value);
    }
  }
  for (const auto& wanted : search_properties) {
    for (const auto& theirs : ad.properties) {
      if (theirs.id == wanted.id &&
          (theirs.size != wanted.size || !std::equal(theirs.value, theirs.value + theirs.size,
                                                     wanted.value))) {
        return std::format("property {:#x} differs", wanted.id);
      }
    }
  }
  return "";
}

// Fixed-size types only.
std::vector<SessionProperty> LoadProperties(uint8_t* base, uint32_t address, uint32_t count) {
  std::vector<SessionProperty> list;
  for (uint32_t i = 0; address && i < count; ++i) {
    const uint32_t p = address + i * kPropertySize;
    SessionProperty property;
    property.id = guest::LoadU32(base, p);
    const uint8_t type = guest::LoadU8(base, p + 8);
    property.size = (type == 1 || type == 5) ? 4 : (type == 2 || type == 3 || type == 7) ? 8 : 0;
    if (property.size == 0) continue;  // strings and blobs: not matched on
    LoadBytes(base, p + 16, property.value, property.size);
    list.push_back(property);
  }
  return list;
}

// The game changes these when the host edits the lobby's rules.
void UpdateHostedRules() {
  for (auto& s : g_sessions) {
    if (!s.host || Racing()) continue;
    s.ad.contexts = g_user_contexts;
    s.ad.properties = g_user_properties;
    s.changed = true;  // sent by RefreshAdvertisement, at most twice a second
  }
}

}  // namespace

void OnNetState(uint32_t state) {
  // Menus held at 30 Hz from the start through the race, or the joiner's
  // lobby could miss its step on to the race at high frame rates.
  const bool starting = state == 4102 || state == 4103;
  const bool was_starting = g_net_state == 4102 || g_net_state == 4103;
  if (starting != was_starting) {
    subtick::GameMessages_HoldMenusAt30Hz(starting);
    Log("menus {} at 30 Hz (net state {})", starting ? "held" : "released", state);
  }
  g_net_state = state;
  // In a race the joiner keeps its ticks in step with the host's.
  const bool hosting = std::any_of(g_sessions.begin(), g_sessions.end(),
                                   [](const LocalSession& s) { return s.host; });
  TickSync_SetRacing(Racing(), hosting);
}

void RefreshAdvertisement() {
  for (auto& s : g_sessions) {
    if (!s.host) continue;
    // A started session stays searchable on Live while it has open slots,
    // so it's listed again in the lobby after a race.
    const bool wanted = !Racing() && (!s.started || g_net_state == 4107);
    if (!wanted) {
      if (s.listed) {
        s.listed = false;
        GetLink().Advertise(nullptr);
        Log("hosted session unlisted (net state {})", g_net_state);
      }
      continue;
    }
    if (!s.listed) {
      s.listed = true;
      s.ad.contexts = g_user_contexts;
      s.ad.properties = g_user_properties;
      s.changed = true;
      Log("hosted session listed (net state {})", g_net_state);
    }
    // The host sits in a private slot when there is one (1v1: 1 public, 1 private).
    const int joined = AcceptedStreamCount() + (s.host_in_private ? 0 : 1);
    const uint8_t filled = uint8_t(std::min(joined, 255));
    if (filled != s.ad.filled_public) {
      s.ad.filled_public = filled;
      Log("hosted session: {} of {} public slots filled", filled, s.ad.max_public);
      s.changed = true;
    }
    // Lobby updates are rate limited on EOS, and the game sets its rules a
    // value at a time: changes go out together, at most twice a second.
    const auto now = std::chrono::steady_clock::now();
    if (s.changed && now - s.last_sent >= std::chrono::milliseconds(500)) {
      s.changed = false;
      s.last_sent = now;
      GetLink().Advertise(&s.ad);
    }
  }
}

}  // namespace sbx::online

using namespace sbx::online;
using guest::At;
using offline::OverlappedRecord;

// The calls below: with online off, the system's answer alone
// (offline_answers.h); else ours over or instead of it.

// XUserSetContext(user, id, value, overlapped)
uint32_t sbx::online::UserSetContext(guest::Guest& g, uint32_t user, uint32_t id, uint32_t value,
                                     uint32_t overlapped) {
  if (!Enabled()) {
    return offline::SetContext(g, At<OverlappedRecord>(overlapped));
  }
  std::lock_guard hold(Lock());
  if (user == 0) {
    Log("XUserSetContext {:#x} = {}", id, value);
    SetContext(g_user_contexts, id, value);
    UpdateHostedRules();
  }
  return offline::SetContext(g, At<OverlappedRecord>(overlapped));
}

extern "C" GUEST_FUNC(sub_82292918) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserSetContext(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// XUserSetProperty(user, id, size, value, overlapped)
uint32_t sbx::online::UserSetProperty(guest::Guest& g, uint32_t user, uint32_t id, uint32_t size,
                                      uint32_t value, uint32_t overlapped) {
  if (!Enabled()) {
    return offline::SetProperty(g, At<OverlappedRecord>(overlapped));
  }
  uint8_t* base = g.base;
  std::lock_guard hold(Lock());
  if (user == 0 && value && (size == 4 || size == 8)) {
    SessionProperty property;
    property.id = id;
    property.size = uint8_t(size);
    LoadBytes(base, value, property.value, size);
    Log("XUserSetProperty {:#x} = {}", property.id,
        size == 4 ? std::to_string(guest::LoadU32(base, value))
                  : std::format("{:#018x}", (uint64_t(guest::LoadU32(base, value)) << 32) |
                                                guest::LoadU32(base, value + 4)));
    auto it = std::find_if(g_user_properties.begin(), g_user_properties.end(),
                           [&](const SessionProperty& p) { return p.id == property.id; });
    if (it == g_user_properties.end()) {
      g_user_properties.push_back(property);
    } else {
      *it = property;
    }
    UpdateHostedRules();
  }
  return offline::SetProperty(g, At<OverlappedRecord>(overlapped));
}

extern "C" GUEST_FUNC(sub_822929B8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserSetProperty(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                            ctx.r7.u32);
}

// XSessionCreate(flags, user, public slots, private slots, nonce*, info*,
// overlapped, handle*)
uint32_t sbx::online::SessionCreate(guest::Guest& g, uint32_t flags, uint32_t user,
                                    uint32_t public_slots, uint32_t private_slots, uint32_t nonce,
                                    uint32_t info, uint32_t overlapped, uint32_t handle_out) {
  auto answer = [&] {
    return offline::CreateSession(g, flags, user, nonce, info, At<OverlappedRecord>(overlapped),
                                  At<guest::u32_be>(handle_out));
  };
  if (!Enabled()) {
    return answer();
  }
  uint8_t* base = g.base;
  std::lock_guard hold(Lock());
  Pump();
  const uint32_t result = answer();
  if (!Succeeded(result) || !handle_out) return result;

  LocalSession session;
  session.handle = guest::LoadU32(base, handle_out);
  session.host = (flags & kCreateHost) != 0;
  const bool networked = (flags & (kCreateMatchmaking | kCreatePeerNetwork)) != 0;
  if (!networked) return result;  // stats only (time records)

  if (session.host) {
    SessionAd& ad = session.ad;
    RandomBytes(ad.id, 8);
    ad.id[0] = uint8_t((ad.id[0] & 0x0F) | 0x80);  // XNKID: online peer session
    RandomBytes(ad.key, 16);
    ad.host = GetLink().LocalAddress();
    ad.max_public = uint8_t(std::min<uint32_t>(public_slots, 255));
    ad.max_private = uint8_t(std::min<uint32_t>(private_slots, 255));
    session.host_in_private = private_slots > 0;
    ad.filled_public = session.host_in_private ? 0 : 1;
    ad.filled_private = session.host_in_private ? 1 : 0;
    ad.contexts = g_user_contexts;
    ad.properties = g_user_properties;
    if (info) StoreSessionInfo(base, info, ad);
    if (nonce) {
      const uint64_t value = Random()();
      guest::StoreU32(base, nonce, uint32_t(value >> 32));
      guest::StoreU32(base, nonce + 4, uint32_t(value));
    }
    Log("hosting a session ({} public, {} private slots, flags {:#x})", public_slots,
        private_slots, flags);
    GetLink().Advertise(&ad);
    session.listed = true;
  } else {
    const Address host = info ? guest::LoadU32(base, info + 8) : 0;
    Log("joining the session at {}", host::ToString(host));
  }
  g_sessions.push_back(std::move(session));
  return result;
}

extern "C" GUEST_FUNC(sub_8255BC88) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionCreate(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                          ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
}

// XSessionDelete(handle, overlapped)
uint32_t sbx::online::SessionDelete(guest::Guest& g, uint32_t handle, uint32_t overlapped) {
  if (!Enabled()) {
    return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
  }
  std::lock_guard hold(Lock());
  if (LocalSession* s = FindSession(handle)) {
    if (s->host) {
      GetLink().Advertise(nullptr);
      Log("hosted session deleted");
    }
    std::erase_if(g_sessions, [&](const LocalSession& x) { return x.handle == handle; });
  }
  return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
}

extern "C" GUEST_FUNC(sub_8255BEB8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionDelete(g, ctx.r3.u32, ctx.r4.u32);
}

// XSessionModify(handle, flags, public slots, private slots, overlapped)
uint32_t sbx::online::SessionModify(guest::Guest& g, uint32_t handle, uint32_t flags,
                                    uint32_t public_slots, uint32_t private_slots,
                                    uint32_t overlapped) {
  if (!Enabled()) {
    return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
  }
  std::lock_guard hold(Lock());
  if (LocalSession* s = FindSession(handle); s && s->host) {
    s->ad.max_public = uint8_t(std::min<uint32_t>(public_slots, 255));
    s->ad.max_private = uint8_t(std::min<uint32_t>(private_slots, 255));
    s->ad.contexts = g_user_contexts;
    s->ad.properties = g_user_properties;
    if (s->listed) s->changed = true;  // sent by RefreshAdvertisement
  }
  return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
}

extern "C" GUEST_FUNC(sub_8255BE18) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionModify(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                          ctx.r7.u32);
}

// XSessionStart(handle, flags, overlapped): unlisted until the lobby after the race.
uint32_t sbx::online::SessionStart(guest::Guest& g, uint32_t handle, uint32_t flags,
                                   uint32_t overlapped) {
  if (!Enabled()) {
    return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
  }
  std::lock_guard hold(Lock());
  if (LocalSession* s = FindSession(handle); s && s->host && !s->started) {
    s->started = true;
    s->listed = false;
    GetLink().Advertise(nullptr);
    Log("hosted session started");
  }
  return offline::UpdateSession(g, At<OverlappedRecord>(overlapped));
}

extern "C" GUEST_FUNC(sub_8255C2E0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionStart(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XSessionSearchEx(procedure, user, max results, users, property count,
// context count, properties*, contexts*, results size*, results*,
// overlapped). The wrapper clears the result count, so ours go in after it.
uint32_t sbx::online::SessionSearch(guest::Guest& g, uint32_t procedure, uint32_t user,
                                    uint32_t max_results, uint32_t users, uint32_t property_count,
                                    uint32_t context_count, uint32_t properties,
                                    uint32_t contexts, uint32_t size_address, uint32_t results,
                                    uint32_t overlapped) {
  auto answer = [&] {
    return offline::SearchSessions(g, max_results, At<guest::u32_be>(size_address),
                                   At<offline::SessionSearchResults>(results),
                                   At<OverlappedRecord>(overlapped));
  };
  if (!Enabled()) {
    return answer();
  }
  uint8_t* base = g.base;
  std::lock_guard hold(Lock());
  property_count &= 0xFFFF;
  context_count &= 0xFFFF;

  std::vector<SessionContext> search_contexts;
  for (uint32_t i = 0; contexts && i < context_count; ++i) {
    search_contexts.push_back({guest::LoadU32(base, contexts + i * kContextSize),
                               guest::LoadU32(base, contexts + i * kContextSize + 4)});
  }
  const auto search_properties = LoadProperties(base, properties, property_count);

  const uint32_t result = answer();
  if (!Succeeded(result) || !results || !size_address) return result;

  std::vector<SessionAd> found;
  for (auto& ad : GetLink().Search()) {
    const std::string mismatch = Mismatch(ad, search_contexts, search_properties);
    if (!mismatch.empty()) {
      Log("search: skipped the session at {}: {}", host::ToString(ad.host), mismatch);
    } else if (found.size() < max_results) {
      found.push_back(std::move(ad));
    }
  }

  // XSESSION_SEARCHRESULT_HEADER (count, results*), the results, then each
  // one's properties and contexts, as long as they fit the buffer.
  const uint32_t buffer_end = results + guest::LoadU32(base, size_address);
  const uint32_t array = results + 8;
  uint32_t extra = array + uint32_t(found.size()) * kSearchResultSize;
  for (size_t i = 0; i < found.size(); ++i) {
    const SessionAd& ad = found[i];
    const uint32_t entry = array + uint32_t(i) * kSearchResultSize;
    for (uint32_t b = 0; b < kSearchResultSize; b += 4) guest::StoreU32(base, entry + b, 0);
    StoreSessionInfo(base, entry, ad);
    guest::StoreU32(base, entry + 60, ad.max_public > ad.filled_public
                                          ? ad.max_public - ad.filled_public : 0);
    guest::StoreU32(base, entry + 64, ad.max_private > ad.filled_private
                                          ? ad.max_private - ad.filled_private : 0);
    guest::StoreU32(base, entry + 68, ad.filled_public);
    guest::StoreU32(base, entry + 72, ad.filled_private);

    const uint32_t property_bytes = uint32_t(ad.properties.size()) * kPropertySize;
    if (extra + property_bytes <= buffer_end && !ad.properties.empty()) {
      for (size_t p = 0; p < ad.properties.size(); ++p) {
        const uint32_t at = extra + uint32_t(p) * kPropertySize;
        for (uint32_t b = 0; b < kPropertySize; b += 4) guest::StoreU32(base, at + b, 0);
        guest::StoreU32(base, at, ad.properties[p].id);
        guest::StoreU8(base, at + 8, uint8_t(ad.properties[p].id >> 28));  // XUSER_DATA type
        StoreBytes(base, at + 16, ad.properties[p].value, ad.properties[p].size);
      }
      guest::StoreU32(base, entry + 76, uint32_t(ad.properties.size()));
      guest::StoreU32(base, entry + 84, extra);
      extra += property_bytes;
    }
    const uint32_t context_bytes = uint32_t(ad.contexts.size()) * kContextSize;
    if (extra + context_bytes <= buffer_end && !ad.contexts.empty()) {
      for (size_t c = 0; c < ad.contexts.size(); ++c) {
        guest::StoreU32(base, extra + uint32_t(c) * kContextSize, ad.contexts[c].id);
        guest::StoreU32(base, extra + uint32_t(c) * kContextSize + 4, ad.contexts[c].value);
      }
      guest::StoreU32(base, entry + 80, uint32_t(ad.contexts.size()));
      guest::StoreU32(base, entry + 88, extra);
      extra += context_bytes;
    }
  }
  guest::StoreU32(base, results, uint32_t(found.size()));
  guest::StoreU32(base, results + 4, array);
  Log("search: {} session(s) listed", found.size());
  return result;
}

// The last three arguments on the caller's stack (+84, +92, +100).
extern "C" GUEST_FUNC(sub_8255C428) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionSearch(
      g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32,
      ctx.r10.u32, guest::LoadU32(base, ctx.r1.u32 + 84), guest::LoadU32(base, ctx.r1.u32 + 92),
      guest::LoadU32(base, ctx.r1.u32 + 100));
}

// XUserGetSigninState(user): 2, signed in to Live.
uint32_t sbx::online::UserSigninState(guest::Guest& g, uint32_t user) {
  if (!Enabled()) {
    return offline::SignInState(user);
  }
  return user == 0 ? 2 : 0;
}

extern "C" GUEST_FUNC(sub_82292A68) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserSigninState(g, ctx.r3.u32);
}

// XUserCheckPrivilege(user, privilege, result*): every privilege granted.
uint32_t sbx::online::UserCheckPrivilege(guest::Guest& g, uint32_t user, uint32_t privilege,
                                         uint32_t result) {
  if (!Enabled() || (user != 0 && user != 0xFF)) {
    return offline::CheckPrivilege(user, privilege, At<guest::u32_be>(result));
  }
  if (result) guest::StoreU32(g.base, result, 1);
  return 0;
}

extern "C" GUEST_FUNC(sub_82292A70) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserCheckPrivilege(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XUserGetXUID(user, xuid*)
uint32_t sbx::online::UserGetXuid(guest::Guest& g, uint32_t user, uint32_t xuid) {
  if (!Enabled() || user != 0 || !xuid) {
    return offline::GetProfileId(user, At<offline::u64_be>(xuid));
  }
  const uint64_t id = LocalXuid();
  guest::StoreU32(g.base, xuid, uint32_t(id >> 32));
  guest::StoreU32(g.base, xuid + 4, uint32_t(id));
  return 0;
}

extern "C" GUEST_FUNC(sub_82292CA8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserGetXuid(g, ctx.r3.u32, ctx.r4.u32);
}

// XUserGetName(user, buffer, size)
uint32_t sbx::online::UserGetName(guest::Guest& g, uint32_t user, uint32_t buffer, uint32_t size) {
  const uint32_t room = std::min<uint32_t>(size, 16);
  if (!Enabled() || user != 0 || !buffer || room == 0) {
    return offline::GetProfileName(user, buffer, size);
  }
  const std::string& name = LocalName();
  uint32_t i = 0;
  for (; i + 1 < room && i < name.size(); ++i) guest::StoreU8(g.base, buffer + i, uint8_t(name[i]));
  guest::StoreU8(g.base, buffer + i, 0);
  return 0;
}

extern "C" GUEST_FUNC(sub_82292A60) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserGetName(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XUserReadProfileSettings(title, user, count, ids*, size*, results*,
// overlapped). The net layer reads 26 settings (sub_821479C8, ids at
// 0x82008DE0) and keeps the gamercard region (sub_8214C8D0); the system's is
// 0. The system fills the results before it returns, so online_region goes over
// them afterwards. XUSER_READ_PROFILE_SETTING_RESULT (count, settings*), then
// 40-byte XUSER_PROFILE_SETTINGs: source +0, ID +16, type +24, value +32.
uint32_t sbx::online::UserReadProfileSettings(guest::Guest& g, uint32_t title, uint32_t user,
                                              uint32_t count, uint32_t ids, uint32_t size,
                                              uint32_t results, uint32_t overlapped) {
  const uint32_t result =
      offline::ReadProfileSettings(g, title, user, count, At<guest::u32_be>(ids),
                                   At<guest::u32_be>(size), results, At<OverlappedRecord>(overlapped));
  if (!Enabled() || user != 0 || !results || !Succeeded(result)) return result;
  uint8_t* base = g.base;
  constexpr uint32_t kGamercardRegion = 0x10040005;
  constexpr uint32_t kSettingSize = 40;
  const uint32_t setting_count = guest::LoadU32(base, results);
  const uint32_t settings = guest::LoadU32(base, results + 4);
  for (uint32_t i = 0; settings && i < setting_count && i < 32; ++i) {
    const uint32_t setting = settings + i * kSettingSize;
    if (guest::LoadU32(base, setting + 16) != kGamercardRegion) continue;
    const uint32_t region = LocalRegion();
    guest::StoreU32(base, setting + 0, 1);  // source: the profile
    guest::StoreU32(base, setting + 32, region);
    Log("profile: gamercard region {}", region);
  }
  return result;
}

extern "C" GUEST_FUNC(sub_8255CCB8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserReadProfileSettings(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                    ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                                                    ctx.r9.u32);
}
