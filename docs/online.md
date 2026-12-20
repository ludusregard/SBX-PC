# Online play

SBX answers the game's Xbox Live and socket calls itself (`src/online/`), so
online races work without Xbox Live. The game's own net code runs unchanged
on top.

Back-ends (`online_backend` in `sbx.toml`):

- `eos` (default): internet play through Epic Online Services. Needs a
  build with the EOS SDK and `eos/config.ini` next to `sbx_pc.exe` (below);
  without them SBX logs why and falls back to `lan`.
- `lan`: matches on the local network, found by broadcast (like System
  Link), or by asking hosts directly by IP. Nothing to sign up for.
- `off`: no online play: one local profile, signed in but not to Live,
  and the session, stats and socket calls answered as without Xbox Live
  (`src/online/offline_answers.cpp`).

F4's Online tab picks it from a list (it applies at the next start).

## Playing on a LAN

On both PCs, in `sbx.toml`:

```toml
online_backend = "lan"
# the name online: the launcher profile's (15 characters at most)
```

One PC hosts a match from the game's online menu; the other searches. Both
need UDP and TCP port 41700 (`online_lan_port`) open in the firewall.
Where broadcasts don't reach (a VPN, another subnet), set
`online_lan_hosts = "192.168.1.20"` (comma separated) on the searching PC.
`online_log = true` logs sessions hosted and found and peers joining and
leaving; `online_log_packets = true` also logs each message the game sends
and gets (type, size, peer), with the race state (type 12, every tick) only
counted every 5 seconds, and each change of the game's net state.

## Playing over the internet (EOS)

On both PCs, in `sbx.toml`:

```toml
online_backend = "eos"
# the name online: the launcher profile's (15 characters at most)
```

and `eos/config.ini` next to `sbx_pc.exe` (the release build includes it; it
is never in Git):

```ini
[eos]
product_id = ...
sandbox_id = ...
deployment_id = ...
client_id = ...
client_secret = ...
```

No Epic account is needed: the first start on a PC makes a device ID and
an EOS user for it, silently. One PC hosts from the online menu; the other
searches and finds it. EOS connects the two PCs directly when it can and
relays the traffic when it can't (NAT), so no ports need opening.

### Building with EOS

The EOS SDK for C (from the Epic developer portal) isn't in Git. Put its
`Include`, `Lib` and `Bin` folders in `sbx_pc/thirdparty/eos_sdk/` (or set
`SBX_EOS_SDK_DIR`); CMake then builds the EOS back-end
(`SBX_HAS_EOS`), links `EOSSDK-Win64-Shipping` (Windows) or
`libEOSSDK-Linux-Shipping.so` (Linux) and copies it next to the exe, and
copies `sbx_pc/eos/config.ini` (git-ignored; `eos/config.example.ini` is
the template) to `eos/` next to the exe. Without the SDK, SBX builds without
the EOS back-end.

The credentials are for a client with a player policy (Peer2Peer, User
required); never put a trusted-server client in the game. For the
leaderboards the policy also needs Stats (ingest the user's own, find) and
Leaderboards (find ranks and user scores).

## Leaderboards and time records

With the EOS back-end and `online_stats` on (the default; F4 Online >
General, per profile), the game's stats go to EOS Stats and its rankings
are read from EOS Leaderboards (`src/online/stats.cpp` over
`stats_boards.cpp`, the back-end's `StatsService` in `eos_link.cpp`). With
the LAN back-end, online off, `online_stats` off or before the EOS login,
the calls are answered as before: empty reads, writes nowhere.

**Writes.** The game writes stats with XSessionWriteStats (`sub_8255C520`),
a list of views (XSESSION_VIEW_PROPERTIES), each a list of properties:

- the time attack (`OnlineMatch::WriteStats`, `sub_8228FEC8`, after a time
  is set): its board's view (1 to 16, a course each, `[0x826B6DB0]`) with
  the time in ms (`0x20000006`, int64), the time left of 60 minutes
  (`0x20000009`, int64: Live's rating), the region (`0x1000000B`, int32)
  and the car (`0x1000000C`, int32);
- an online race (`Network::WriteStats`, `sub_82147C80`, for each player):
  the skill view (`0xFFFF0000`: the relative score `0x1000800A` and the team
  `0x1000800B`, which Live turned into the TrueSkill columns) and, in a
  ranked match or for this PC's player, view 18 with the race (`0x20000005`,
  1), the win (`0x20000004`, 1 or 0), the points (`0x20000008`) and the
  region (`0x1000000B`);
- players leaving a started ranked session (`NetSession::LeaveLocal` and
  `LeaveRemote`, `sub_8214D038`, `sub_8214D198`): the skill view alone.

Each view's properties go to the stats below with `EOS_Stats_IngestStat`,
as the player's EOS product user (a player client may only ingest its own
user's stats, so the other players' writes are skipped; each PC writes its
own). The time left isn't kept (it is the time's other side); the skill view
isn't kept (no TrueSkill on EOS: its reads give null columns, which the game
reads as a new player's 3 and 1). A time attack's region and car go in only
with a better time (or the first), so the board's row keeps its best time's
car; the time goes in every time (MIN keeps the best). Values are clamped to
32 bits (EOS stats are int32).

**Reads.** The game reads with:

- `XUserCreateStatsEnumeratorByRank` (`sub_82292BE8`) or `ByXuid`
  (`sub_82292C48`), then `XEnumerate` (`sub_82293778`) with its request
  record: the ranking screen's boards (by rank, 100 rows), the time
  attack's results menu (around the player, 100 rows), the lobby's view 18
  rankings (from rank 1);
- `XUserReadStats` (`sub_82292B00`): the time attack's session player's
  row before and after the race (its rank decides the top-20 ghost
  question), and the lobby's skill read (no request record: answered at
  once, null columns).

A read with a request record is answered from EOS: the record stays pending
(997) while `EOS_Leaderboards_QueryLeaderboardRanks` (the board's top 1000)
and then `EOS_Leaderboards_QueryLeaderboardUserScores` (the page's players'
other columns) run on the pump, then the results are written and the record
completed (InternalLow 0; InternalHigh 1 for XEnumerate, 0 for
XUserReadStats). The results are the Xbox's XUSER_STATS_READ_RESULTS:
views, 48-byte rows (XUID, rank from 1, rating, name, columns), 24-byte
columns (id, XUSER_DATA: int64 for times and counts, int32 for the region
and car, null for a column without a value), big-endian, each view's rows
after the views and each row's columns after its view's rows. An
enumerator's size is the Xbox's: the views and `rows` rows of their columns.

- Rows: by rank, from the first rank asked; around a player, from rank 1
  when they're in the first `rows`, else with them in the middle; no rows
  when they aren't on the board (the results menu then uploads the time).
  XUserReadStats gives a row for each player asked about, rank 0 and their
  stats from the user scores when they're off the top 1000, null columns
  when EOS doesn't know them.
- The rating: a time board's time left (60 minutes less the time), view 18's
  points. The total rows: the records EOS gave (at most 1000).
- XUIDs: this PC's player is their own XUID (`LocalXuid`); another EOS
  user gets `0x0009` and 48 bits of a hash of their product user id, the
  same on every PC. Names: the EOS display name (the profile's name given at
  login), cut to 15 characters.
- A time written this run that EOS's board doesn't show yet (ingesting
  takes a moment) is put in its place on the board read, so the read right
  after the race has the new rank.
- A leaderboard EOS can't read (not made on Epic's side, or the policy
  refuses) gives an empty board, logged once.
- The answer is dropped if the game has moved on before EOS answered (the
  request record no longer pending, or the results buffer at
  `[0x826B65A0]` freed or replaced); a newer read on the same record
  replaces an older one.

**What's ranked.** A write goes to EOS only when the run is ranked
(`launcher::cars::RankedRun`, checked in `SessionWriteStats` and before a
ghost upload in `OnlineMatch::UploadGhost`):

- the game is stock as SBX ships it: `patches` on and the gameplay
  fingerprint equal to the stock + `PATCH_DATA` baseline (no mod package
  changes a gameplay table or file; `docs/modding.md`, "The gameplay
  fingerprint"; addon cars' own rows don't count; the installed table files
  are taken as stock);
- on a time board, the car is a stock car; of the cut cars (ECLI, S30, L86,
  T86) only while `unlock_cut_cars` is on; addon cars never.

Otherwise nothing is written (the board's other views of the same write
too), no ghost goes up, and a notice says why ("Not ranked"). The time is
still the game's own: its records in the save are kept as always.

**Ghosts.** A time in the top 20 is followed by a ghost upload; picking a
row on the ranking screen downloads its ghost. Ghosts aren't stored
anywhere yet: online, `XStorageBuildServerPath(ByXuid)` (`sub_8255CD70`,
`sub_8255CE28`) now make a path (they failed before, which left the time
attack's session waiting on the upload for good once a time was in the top
20), and the transfers fail as requests: the upload ends the session as a
failed request (the menu still says sent), a download shows the game's
"no ghost" notice.

Every stats step is logged at debug level (`online: stats:` and
`online: EOS`).

### What to make on Epic's side (Developer Portal)

Under the product's Game Services, in the deployment's sandbox: Stats
first, then the Leaderboards on them. Names are the view (`V` and its
number), then `_C` and the column the game reads (or `_R` for a stat that
only gives the rating).

Stats (16 time boards, `n` = 1 to 16, one per course):

| Stat | Aggregation | From property | Column |
|---|---|---|---|
| `V<n>_C1` | MIN | `0x20000006` the time (ms) | 1, and the board's rank |
| `V<n>_C2` | LATEST | `0x1000000B` the region | 2 |
| `V<n>_C3` | LATEST | `0x1000000C` the car | 3 |
| `V18_C1` | SUM | `0x20000004` wins | 1 |
| `V18_C2` | SUM | `0x20000005` races | 2 |
| `V18_C3` | LATEST | `0x1000000B` the region | 3 |
| `V18_R` | SUM | `0x20000008` points | the rating, and the board's rank |

That is 48 stats for the time boards (`V1_C1` ... `V16_C3`) and 4 for view
18: 52 in all.

Leaderboards (no start or end date):

| Leaderboard ID | Stat | Aggregation | Order |
|---|---|---|---|
| `V1` ... `V16` | `V<n>_C1` | MIN | lowest time first |
| `V18` | `V18_R` | SUM | most points first |

Which course or night variant each of boards 1 to 16 is hasn't been
worked out; the mapping above doesn't depend on it. Property to column was
worked out from the game's own reads and writes (the title data that
defined the views on Live isn't in the repo).

`sbx_pc/tests/online/stats_boards_test.cpp` checks the mapping, what a write
ingests, the pages and the results' bytes from fake EOS records (the build
line is at its top).

## How it works

**Profile.** The online menus and the stats code ask `XUserGetSigninState`
for 2 (signed in to Live); offline the answer is 1 (signed in locally), and
`XUserCheckPrivilege` refuses local profiles, so the menus don't open.
With a back-end on, SBX answers as signed in to Live, grants the
privileges, and gives each PC its own XUID (made from its host name and
online name) and gamertag (the launcher profile's name, else the PC's user name).

**Sessions.** Offline, every session message is answered with "success"
and nothing is filled in, so a search finds no one. With a back-end, SBX lets each of the
game's wrappers complete its request as before, then fills in what Live
would have:

- `XUserSetContext` / `XUserSetProperty`: remembered; a hosted session
  carries them, as on Live.
- `XSessionCreate` as host, with matchmaking or a peer network: a new
  session ID (online-peer XNKID), key and nonce, this PC's XNADDR in the
  XSESSION_INFO, and advertising starts. As a joiner: noted. Stats-only
  sessions (the time-record path) are left alone.
- `XSessionModify`: slots updated. `XSessionStart` and `XSessionDelete`:
  advertising stops.
- `XSessionSearchEx`: the back-end's sessions as XSESSION_SEARCHRESULTs
  (with their properties and contexts), those with an open public slot and
  the searching user's game type and mode (`0x800A`, `0x800B`).

**Sockets.** The game makes two sockets: a VDP datagram socket on port 1000
(race state, voice) and a TCP socket on port 1006 (lobby and race control:
the host listens and accepts its one opponent; online races are 1v1). SBX
answers all of the game's socket calls with virtual sockets, and the
back-end carries their traffic:

- a datagram as an unreliable packet, unchanged (it starts with the game's
  u16 data length, the VDP layout);
- `connect` as a stream-open packet that the peer turns into a socket for
  its listener's `accept`; each send as one reliable, in-order packet (one
  recv returns one); `closesocket` as a stream close;
- a dropped peer resets its streams, so the game sees the disconnect;
- a new connection from a peer replaces an older one on the same ports (the
  game uses port 1006 on both ends and leaves accepted sockets open between
  lobbies), and data always goes to the newest live one.

A peer's address is the `ina` of its XNADDR (`XNetXnAddrToInAddr`); sends to
this PC (the game sends to itself at 127.0.0.1) loop back locally.

**Sockets with online off.** With `online_backend = "off"`, the game's
socket calls go to plain sockets of this PC (`offline_answers.cpp` over
`host_net.cpp`), answered by default as the ReXGlue builds answered them,
quirks included: sendto sends to the port and address
byte-swapped, recvfrom gives the sender's port byte-swapped, the Xbox's
ioctl codes (FIONBIO, FIONREAD) fail on Linux (the sockets stay blocking)
and FIONREAD's count comes back byte-swapped on Windows, select passes the
game's count (0) on, so on Linux every socket comes back ready, and every
failure reports error 31. So system link with online off never worked.
`online_socket_fixes = true` (F4 Online > General, default off) answers
them as the Xbox's Winsock: the game's sockaddr (big-endian, port and
address in network order) goes out and comes back as it is, FIONBIO and
FIONREAD are mapped to this PC's with the argument read and written
big-endian (other commands fail with WSAEINVAL), select's count is worked
out from the sockets (Winsock ignores it), and a failed call sets this PC's
error as Winsock's (would-block and a connection on its way as 10035).
`sbx_pc/tests/online/socket_fixes_test.cpp` checks both ways over loopback
(the build line is at its top).

**The pump.** A background thread runs the back-end every 10 ms, besides
every call the game makes: EOS needs ticking for its connections
(signaling, relays, lobby updates), and a host keeps advertising while the
game sits in a lobby screen calling nothing of ours. A hosted session takes
the host's contexts and properties again when the game changes them (the
lobby's rules), sent at most twice a second.

**The EOS back-end** (`eos_link.cpp`) logs in with EOS Connect and a
device ID (an hour at a time; it logs in again when the SDK says the login
expires). A hosted session is a public lobby in the `sbx-pc:1` bucket, its
slots, ID, key, contexts and properties as lobby attributes; a search lists
the bucket's lobbies (other protocol versions are skipped). The joiner
never joins the lobby: it only needs the owner's EOS user ID. Packets go
over EOS P2P on socket `SBX`, datagrams on channel 0 (unreliable), stream
packets on channel 1 (reliable, ordered), each with a 5-byte header (kind,
from port, to port). Each EOS user gets a made-up 10.x.y.z address from a
hash of its user ID, the same on every PC, so the game's XNADDRs mean the
same thing to both sides.

**The LAN back-end** (`lan_link.cpp`) uses one port for everything: UDP for
datagrams, beacons and search queries, each starting with `SBXD`, a type
byte and the protocol version; TCP, one connection per peer, for the
reliable packets as frames (kind, from port, to port, size, data;
big-endian). A host broadcasts a beacon every second while it advertises
and answers queries with one; a search broadcasts a query (and sends one to
each direct host), waits `online_lan_search_ms`, and lists the beacons
heard in the last 3 seconds.

## Addon cars

An addon car (`docs/modding.md`, "Adding a car") has an id this PC gave it;
another PC may not have it, or have it at another id. So the car messages
carry the key:

- Before part A (message 13), SBX sends its own message, type 40 (the car
  key, reliable): the 16 header bytes of the car messages, the key's length
  and 32 bytes, its content hash (8 bytes) and the base car's id (4). A
  stock car sends an empty key. Part A carries an addon car as its base
  car's id, so no PC ever reads an id past its tables.
- The receiver (`hooks/online_cars.h`) puts its own id for the key in the
  peer's car (`0x826B65F4`) once both messages are in, in either order.
- The peer's addon car not installed here, or with another content hash
  (its CAR.xml differs): the guest can't ready up (`SessionRoom::
  GuestReadyTick`), and the host doesn't take the guest's ready
  (`HostRoomTick`); a notice names the car ("Can't ready up"). The other
  player sees the room wait.
- The LAN and EOS protocol versions are 2 (they were 1): an older SBX
  doesn't know message 40, so the two never see each other's lobbies.

## Game messages (observed)

From `online_log_packets` on two PCs over EOS (relayed), 2026-11-23. The type is the
byte at +2; sizes are on the wire. "VDP" is the datagram socket (port 1000),
"TCP" the stream (port 1006). The receive pump `sub_8214BFC0` dispatches by
type (a `switch`; type 4 calls `sub_82149B80(4102)`, the net state setter,
whose state word is at `0x826B6574`).

| Type | Size | Socket | When |
|---|---|---|---|
| 0 | 260 | VDP | joiner to host, first packet after the search |
| 1 | 284 | VDP | host's answer to 0 |
| 11 | 304 | VDP | joiner, twice, before its TCP connect |
| 13, 14, 15 | 779, 499, 659 | VDP | each side's car data, both ways (again when a car changes) |
| 23 | 9 | TCP (and VDP bursts) | lobby status, every second each way; bursts of ~30 on VDP at a status change |
| 24 | 4 | TCP | host to joiner, lobby setup |
| 25 | 6 | TCP | host to joiner, a rule change (e.g. the course) |
| 8 | 3 | VDP | keepalive, every second each way |
| 16 | 3 | TCP | joiner to host: ready |
| 4 | 3 | TCP (+ VDP to itself) | host: start; the joiner loads the race |
| 21 | 3 | TCP once, then VDP 30/s | each side when loaded; the race begins once both have seen the other's |
| 12 | 75 | VDP | race state, 30/s each way (also in the lobby) |
| 2 | 252 | VDP to itself | host, after a match or a dropped joiner |

A working start (PC B hosts): joiner ready (16) at T, host start (4) at
T+3.2 s, joiner loading 0.7 s later, host 21 at T+7.3 s, joiner 21 at
T+7.4 s, race. Two failed starts (start 1.1 s and 1.7 s after ready): the
start arrived on the joiner, which never loaded or sent 21. Under
investigation; `online_log_packets` also logs the net state changes.

Net states (`0x826B6574`) seen: 9/8 searching, 10 joining, 4097 then 4096
in the lobby, 5 hosting, 4102 start, 4103 the race, 4104 its finish, 4107 the
lobby after a race (a rematch goes 4107 -> 4102 with no new XSessionStart),
4108 then 3 leaving. Leaving goes through `sub_8225E218` (sets 4108).

What the 2026-11-23 logs showed:

- After a race the host sits in 4107 with the session started, and SBX had
  taken it off EOS at XSessionStart, so nobody could find it until the host
  made a new session. The hosted session is now listed again in 4107 and
  taken off while a race starts or runs (4102 to 4104).
- A join right after that PC hosted a session fails 2 s in: the joiner
  never sends its own keepalives (8), and menu page 5 (`sub_8226C930`,
  page table at `0x82011540`) tears the connection down (4108, then 3).
  The next try works. `online_log_packets` now also logs sockets (made,
  bound, closed, port in use) and the menu page with each net state, to
  see what the hosted session leaves behind.
- With PC B as the joiner on PC A's sessions the start (4) arrives and its
  state goes 4102 -> 4103, but its game stays in the menu (no loading at
  all) and never sends 21. As the joiner, PC B also sends its car data (13,
  14, 15) only about 2 s after getting PC A's, where PC A sends its at
  once. Only that direction fails, so it looks like a difference between
  the two PCs' game data (car, course or mod packs that PC B's
  install doesn't have) rather than the link. **Found:** it was the frame
  rate. PC B ran uncapped (`max_fps = 0`, ~720 fps in the menus); with
  `max_fps = 90` it joined first try. Online play now holds the menus at
  30 Hz (`subtick::GameMessages_HoldMenusAt30Hz`) from the start (4102)
  until the race ends (4104). Not yet confirmed uncapped.
- The time-attack leaderboards hang (log 020: XUserReadStats, then
  nothing). The time-record service (`sub_82290540`, state at object
  +0x1462A8) reads the player's stats in state 6 (`sub_82290148`), then in
  state 9 (`sub_822903D8`) waits for the flag at +232 to become 2 (in the
  top 20: then XStorageBuildServerPath, XLiveBase `0x58035`, and an upload
  or download) or 3. Only the results screen (`sub_8221B5C0`, after
  `sub_8228E860` gives the rank) sets it. The read's caller is logged now
  to see which path the leaderboard screen takes. Since then the reads are
  answered from EOS and a top-20 time's ghost upload fails as a request
  instead of leaving the session waiting ("Leaderboards and time
  records").

## The game's calls SBX answers

The game's one-line wrappers around the Xbox imports, overridden in
`src/online/`. Native code calls the typed entries by their Xbox names
(`online/sockets.h`, `sessions.h`, `stats.h`); the adapters only unpack
the registers:

| Function | Call | File |
|---|---|---|
| `sub_82442B88` | socket | sockets.cpp |
| `sub_82442BA0` | closesocket | sockets.cpp |
| `sub_82442BB0` | ioctlsocket | sockets.cpp |
| `sub_82442BC8` | bind | sockets.cpp |
| `sub_82442BE0` | connect | sockets.cpp |
| `sub_82442BF8` | listen | sockets.cpp |
| `sub_82442C08` | accept | sockets.cpp |
| `sub_82442C20` | select | sockets.cpp |
| `sub_82442C40` | recvfrom | sockets.cpp |
| `sub_82442C60` | sendto | sockets.cpp |
| `sub_82442C80` | WSAGetLastError | sockets.cpp |
| `sub_82442C88` | __WSAFDIsSet | sockets.cpp |
| `sub_82442C90` | XNetXnAddrToInAddr | sockets.cpp |
| `sub_82442CA8` | XNetXnAddrToMachineId | sockets.cpp |
| `sub_82442CB8` | XNetGetTitleXnAddr | sockets.cpp |
| `sub_82292918` | XUserSetContext | sessions.cpp |
| `sub_822929B8` | XUserSetProperty | sessions.cpp |
| `sub_8255BC88` | XSessionCreate | sessions.cpp |
| `sub_8255BEB8` | XSessionDelete | sessions.cpp |
| `sub_8255BE18` | XSessionModify | sessions.cpp |
| `sub_8255C2E0` | XSessionStart | sessions.cpp |
| `sub_8255C428` | XSessionSearchEx | sessions.cpp |
| `sub_82292A68` | XUserGetSigninState | sessions.cpp |
| `sub_82292A70` | XUserCheckPrivilege | sessions.cpp |
| `sub_82292CA8` | XUserGetXUID | sessions.cpp |
| `sub_82292A60` | XUserGetName | sessions.cpp |
| `sub_8255CCB8` | XUserReadProfileSettings (the gamercard region) | sessions.cpp |
| `sub_82292BE8` | XUserCreateStatsEnumeratorByRank | stats.cpp |
| `sub_82292C48` | XUserCreateStatsEnumeratorByXuid | stats.cpp |
| `sub_82293778` | XEnumerate (our stats handles only) | stats.cpp |
| `sub_82292B00` | XUserReadStats | stats.cpp |
| `sub_8255C520` | XSessionWriteStats | stats.cpp |
| `sub_8255CD70` | XStorageBuildServerPath | stats.cpp |
| `sub_8255CE28` | XStorageBuildServerPathByXuid | stats.cpp |
| `sub_8255C208` | XSessionArbitrationRegister | stats.cpp |

**Stats.** Signed in to Live, the game reads its time-attack rankings when
it opens a lobby (`sub_82149B80` -> `sub_82147E38`), on the ranking screens
and for ranked matches. Answered with success and nothing written (as
the ReXGlue builds did), the game, which never checks, would read results
that aren't there (a crash reading guest 0x8). Over EOS they are answered
from its leaderboards ("Leaderboards and time records" above); otherwise
with empty but well-formed results: a stats enumerator gets a handle of
ours and its buffer size, and `XEnumerate` on it returns one
XUSER_STATS_READ_RESULTS with a view per spec and no rows (completing the
caller's XOVERLAPPED); `XUserReadStats` gets the same views with a row per
player and null columns; `XSessionArbitrationRegister` lists this PC as the
one registrant.

Answered as offline (`offline_answers.cpp`): `WSAStartup`
(`sub_82442B78`), the other session messages (join, leave, end), the
storage transfers (`XStorageUploadFromMemory`, `XStorageDownloadToMemory`)
and the XLiveBase service messages (app `0xFC`: logon ID,
presence, friends, invites). Voice chat is a null engine
(`src/game/voice.cpp`).

**Name and region.** The name is the launcher profile's (its folder's name),
else the PC's user name (`online_name` was replaced by it); the XUID is made
at the first call. The lobby's flags come from the profile's gamercard region
(XPROFILE_GAMERCARD_REGION, `0x10040005`): the net layer reads 26 profile
settings (`sub_821479C8`, ids at `0x82008DE0`) and keeps the region as the
local player's (`sub_8214C8D0`: `0x826B6D50`, the player's +316). SBX
answers it from `online_region`, an Xbox Live country code (0, none, as
the offline profile). The game doesn't read the console's country
(`ExGetXConfigSetting` only for the time zone and video settings). The
lobby (`sub_8225F368`) turns the local region into a flag with
`sub_8225D9E0`, a switch over 25 codes (the Xbox Live launch countries:
53 Japan is flag 1, 103 United States 24; the list is in
`src/online/regions.h`); any other code, 0 included, shows no flag. F4
offers only those 25.

**Car sounds.** CarSound::Update (`sub_8210FFA0`) plays a car as the
player's (centered in the cockpit view, with the player-only parts: road
noise, wind, horn, blow-off) when its +6148 & 0x81. Online this PC's car has
0x01 (0x401 seen) and the peer's 0x80, so both played as cockpit engines.
`src/online/car_audio_log.cpp` clears 0x80 for the call on a car without
0x01 and puts it back after; with `online_log` it logs each car once.

**Tick sync in a race.** The frame pacer drops late ticks after a stall
(`subtick/frame_pacer.cpp`), which left the stalled PC's game behind its
peer's for good. In an online race (net states 4102-4104) the joiner now
steers its 30 Hz tick rate by up to 10% to stay in step with the host's
(`src/online/tick_sync.cpp`, `FramePacer::SetTickRate`), closing a gap over
about 3 seconds; the host is the clock and never adjusts. It reads the race
state message (type 12, `sub_82172268`): the sender's counter
(`0x826B7130`, u64 at +3) and, at +11, a counter taken as the last one the
sender got from us (the round trip). It steers only once the peer's counter
is seen to advance about 30 a second (else it's off for that race, with a log
line), and only on the change from the offset over the race's first 2
seconds. With `online_log` it logs the start offset and round trip, and a
line when the gap changes by a tick (at most one a second).

## Not done yet

- Addon cars online: written, not yet played between two PCs.
- Leaderboards and time records over EOS: written, not yet tried against
  EOS (the stats and leaderboards have to be made first: "What to make on
  Epic's side"). Not yet: the ghosts (stored nowhere), the skill view
  (TrueSkill), the other players' stats in a ranked race (each PC writes
  its own), boards past EOS's top 1000, a second XEnumerate page.
- Invites and friends: EOS sessions are found by search only (no Epic
  account, so no friends list).
- Arbitration lists only this PC, not the opponent.
- Voice: off. Its type 10 packets are the only ones that can pass EOS P2P's
  1,170-byte limit; EOS drops those.
- Two instances on one PC: both use port 41700, so a LAN test needs two
  PCs.
