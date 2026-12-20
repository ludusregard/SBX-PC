# Car ids

A survey of every place the game keeps, passes or looks up a car id, what
each place does with ids past 71, and the plan for addon car ids (stock
tables keep their addresses; ids past the stock count go to SBX-owned
extension blocks; addon ids are assigned by key in a fixed range up to
32,767; a sidecar save per profile keeps addon state by key). The plan
this serves: `docs/modding-plan.md`. Most of the recommendation is built
(milestone 6): "Status" at the end says what and where.

Sources: the native code in `sbx_pc/src/game` and `src/hooks`, and the asm
comments in `sbx_pc/generated/default/sbx_recomp.*.cpp` (loads and compares
checked there). Offsets are decimal unless written `0x`.

## Summary

- **Width:** a car id is a 32-bit word everywhere it's stored, sent or
  passed: the car object +12, saves, replays, online messages, menu
  entries. Every load that feeds `Params::GetCarSpec`, `GetCarParts`,
  `CarModels::BlockOf` and the name strings is an `lwz` (scanned: no
  `lbz`/`lhz`/`extsb`/`extsh` on an id path). The one narrowing is the
  save's halfword at +24, which keeps `id % 4`. So 32,767 is a policy
  limit, not a storage one.
- **Hard blockers past 71:** `Racers::Add` refuses ids outside 0-71 (no
  race), the three list builders loop 0-71, and the name strings are four
  back-to-back runs of 72 (`1647 + id` for id 72 is car 0's second name).
- **Silent misreads:** most per-car tables have no bound check
  (`GetCarSpec`, `GetCarParts`, TachFaces, the editors' layouts, the
  by-block tables), so a missed site reads its neighbor instead of failing.
- **Two indexes:** some tables go by car id, most model and render tables by
  **model block** (45 blocks, a different order, from `CarModels::BlockOf`).
  Addon cars need both, and block-based asset ids (`890 + 226 x block`) run
  into the next set's ids at block 45.
- **Sentinels:** 72 is the online "peer's car not received yet"; -1 is "no
  car" (leaderboard column, picture frame, racer index); `BlockOf` and
  `CarSpriteKind` give 0 (the RX7's block) for anything unknown, silently.
- **Saves:** the stock save holds ids in the garage slots, the unlock bits
  (only 96, and bits 96+ are the part unlock bits), the last 15 results,
  the course records and the career pick. Replays hold them in the header,
  every racer's car and the file name.

## 1. Where a car id is stored or passed

### The save (`TXR_DATA_1`, 129,200 bytes, big-endian)

From `src/game/save_data.h` (offsets from the native structs; the old
converter's 6,336 in `docs/game_data.md` is 4 off).

| Place | Offset | Type | Notes |
|---|---|---|---|
| Garage car's id | `6344 + 1964 x slot` (slot 0-49; car object +12 inside the 1,964-byte `SavedCar` at `6332 + 1964 x slot`) | u32 | Read through the list nodes at 6120 (`SaveGarage::CarAt`); selected place at 104536. |
| Garage car's owned parts | slot + 1900, 15 words | bits | Per part, not per car id: unaffected by the id. |
| Car unlock bits | `0x1985C` (104540), 3 words | bit n of word n/32, LSB first | 96 bits, 72 used (new game ORs `0x6BFDF3`). Readers: `car_dealer.cpp:194`, `car_list.cpp:1714`, `type12_car_pick.cpp:474`; writer: `RewardsGrant` kind 38 (`career_progress.cpp:340-343`, arg = car id from the data tables). Words 3+ are the part unlock bits (104552): id 96+ reads and sets part bits. |
| Career pick | 24 (`entries_12[1].unknown_4`) | u16 | `id % 4` only (`career_progress.cpp:419`). Fine for any id. |
| Last results (`Stats`) | `5040 + 48 x k` (k 0-14) | i32 | `ResultRecord::car_id`, written by `career_progress.cpp:558`, read by event tests (`career.cpp:131`). |
| Course records | `119980 + 408 x r + 28 x e` (r 0-21 = course x 2 + traffic, e 0-9) | u32 | `CourseEntry::words[0]` (`race_end.cpp:188`); shown as `1719/1647 + id` (`type67_lists.cpp:3114`), copied by `car_settings.cpp:1069`. |
| Item results, rivals beaten | 104752 ... | | By data-table item id (opponent), not car id. |
| Two-player block | slot 1, each player's save up to course records | as above | Same offsets per player. |

### Replays and ghosts (`Replay`, 1,334,880 bytes, `replay_snapshots.h`)

| Place | Offset | Type | Notes |
|---|---|---|---|
| Header: the stage's first four racers' cars | +12, 4 words | u32 | `KeepReplay` (`replay_snapshots.cpp:461`). |
| Each racer's car head (1,880 bytes of the car) | `+120 + 1904 x n` (n 0-112) | u32 | The race is rebuilt from these through `Car::Refresh`, i.e. from the spec by id. |
| `ReplayRecord` +24 | in the saved file's **name** | u32 printed by the 40-byte format at `0x82011C54` into a 42-byte name | `after_race_menu.cpp:297`; read back with sscanf (`save_interface.cpp:1170`); shown as `kCarStrings + id` (`replay_theater.cpp:324`). |
| Ghost upload/download | the whole replay | | `UploadGhost` (`online_requests.cpp:351`). Not stored anywhere yet (`docs/online.md`). |

### Online

| Place | Type | Notes |
|---|---|---|
| Car message 13 (`SendCarPartA`, `online_room.cpp:2536`) | u32 at payload pack +12 (message +31) | The 1,880-byte car packed in 760/480/640 bytes (13-15). Received into `0x826B65E8` (`network.cpp:2733`), the id at `0x826B65F4`; `OnlineCar::Unpack` (`type12_screens.cpp:1178`) copies it as is, then `Car::Refresh` builds from the local spec. |
| Peer car "not yet" | u32 == **72** | `AskMissingCarPart` (`online_room.cpp:2243`), host and guest ticks (`sub_8226CBB8`, `sub_8226D320`). |
| Profile card car names | `car > 71`: no text | `SessionRoomShowCard` (`online_room.cpp:593`). |
| Time attack car | u32 `OnlineMatch` +216 (`kOnlineRecord[54]`) | `online_mode.cpp:637`, `type12_car_pick.cpp:1613`. |
| Leaderboard car column | property `0x1000000C`, int32; EOS stat `V<n>_C3` (LATEST) | Written by `WriteStats` (`online_requests.cpp:308`), shown as `kMakers/kCars + car` (`online_ranking.cpp:737-751`; -1 when no board). Other players' ids are shown with the local strings. |
| Race state (msg 12) and `LinkCarState` | none | No car id. `Leaderboard::CarLogo` (`sub_8225D9E0`) is by region, not car. |

### Race set-up

| Place | Type | Notes |
|---|---|---|
| `Car` +12 (3,896 bytes; `RacerRecord`, garage stage +844, dealer and pick copies) | u32 | `Car::SetModel` (`race_setup.cpp:304`), `Car::Clear` sets 0. |
| `CarBuild` +2784 | u32 | Rivals' builds in item records (BUILD 94, +160) and `Car::FromBuild`. |
| `Racers::Add` (`sub_820FF9B0`, `race_setup.cpp:525`) | signed `0 <= id < 72` | Else returns -1: the car isn't added. |
| Event condition kind 31 (`race_event.cpp:499`) | i32 args | Car id one of four (data tables). |
| Reward kind 38 (`career_progress.cpp:340`) | i32 arg | A car's unlock bit. |

### Menu and screen state (transient, all u32)

`CarDealerEntry` +8432, `Type12CarEntry` +8432, the car list entries
(`kEntryCarId`), `PowerGraphData` +28, `SpecSheetData::car`,
`RaceResultsRecord` +12, `ReplayRecord` +24, the garage stage's car +844,
`OnlineMatch` +216. Widths are fine; the code reading them needs the
accessors below.

### Function parameters and compares

| Function | Id in | Check |
|---|---|---|
| `Params::GetCarSpec` (`sub_820C9C38`) | r3 | none: `mulli r11,r3,8432` |
| `Params::GetCarParts` (`sub_820C9BA0`) | r4 | none: `mulli` by 280/168/84/108/72 |
| `CarModels::BlockOf` (`sub_82158AD0`) | r3 | `cmplwi (id-1),70`, else 0 |
| `CarSpriteKind` (`sub_82126740`) | r3 | same, else 0 |
| `Racers::Add` (`sub_820FF9B0`) | car +12 | `cmpwi 0` / `cmpwi 72` |
| List builders (`sub_8217F2A0`, `sub_82272370`, `sub_8224A0E8`) | loop | `cmpwi id,72` |
| Car pictures (`CarCard::Fill`, `GarageScreen::SetCarRow`, `RowPanel::SetRow`, `Type12CarPick::ShowCarRows`, `SetSpareRow`) | | `cmpwi 71` |
| Session room cards (`sub_82269538`, `sub_8226C500`) | | `cmplwi 71` |
| `WheelShop::MaxInchUp` (`sub_821ED5D8`) | | 23 entries, else 0 |

All callers of the first three load the id with `lwz` (from car +12,
dealer entry +8432, tuning +224, stage +844, a list word).

## 2. Per-car tables

### By car id

| Table | Where | Stock rows | Bound |
|---|---|---|---|
| Car specs (BUILD 72) | `GetCarSpec` (`car_specs.cpp:252`) | 72 x 8,432 (count = file size / 8,432 at params +56) | none |
| Engine stages, tires, paint, stock wheel | inside the spec record | 16, 21 + 21, 13 slots, 1 | per record |
| Aero parts (BUILD 74-82) | `GetCarParts` (`car_specs.cpp:495`) | 23 road cars; list byte (block 2 +131) nonzero uses car 0's only in `Car::CopySpec` (`car_specs.cpp:550`) | none; 6 garage callers pass the id straight |
| `TachFaces`, `SplitTachFaces`, `AltTachFaces` | `race_hud_object.cpp:532, 1671, 2007` | 72 x 16 | none (row 72 is `SignColors`) |
| `PageLayouts` (vinyl) | `vinyl_editor.cpp:259` | 23 cars x 2 | none |
| `AreaLayouts` (stickers) | `sticker_editor.cpp:323` | 23 cars x 8 | none |
| `InteriorMarks` | `tuning_menu_pages.cpp:1426` | 23 x 7 pairs | none |
| Inch-ups | `tuning_menu_pages.cpp:224` | 23 | yes (0) |
| Aero pictures, tuning car picture `184 + id` | `tuning_commands.cpp:4197, 3216` | 23 | yes (<= 22) |
| Car pictures (frame 0-44) | `CardPicture` `car_dealer.cpp:1119`, `LogoFrame` `car_list.cpp:814`, `CarPicture` `type12_car_pick.cpp:201`, `garage_screen.cpp:1118` | ids 0-34, 43, 47-56, 71 | else -1 |
| `CarSpriteKind` | `race_overlays.cpp:2158` | 71 (same values as `BlockOf`) | else 0 |
| Name strings `1647 + id` (maker line), `1719 + id` (name), `1791 + id` (class), `1863 + id` (help) | about 80 sites in 23 files | 72 each, back to back | none |
| Maker name `1935 + spec byte 129` | | by maker byte | |
| Unlock bits | save `0x1985C` | 96 bits | none |

### By model block (`CarModels::BlockOf`; blocks 0-44, traffic separate)

| Table | Where | Stock rows | Bound |
|---|---|---|---|
| Set a/b/c assets: body `890/11060/19925 + 226/197/55 x block`, node file +2, interior parts | `car_models.cpp:313-341, 556-567, 583-585` | 45 | none (block 45 set a = set b's first id) |
| Part slots `893 + 226 x block + slot`, set b `11060 + 197 x block` | `scene_models.cpp:781, 831`, `hooks/unlock_cut_cars.cpp:127` | 45 | none |
| Stock wheel model (wheel i = block) | `Wheels::PickSetA/B`, `sub_820D3620` (fixed wheels for blocks 18+), `hooks/cut_car_wheels.cpp` | blocks 0-19 | signed compare, else AD00 |
| `PaintRecords` (dial ranges) | `model.h:362` | 45 x 48 | none |
| `CockpitPoints` | `race_camera.cpp:211` | 45 x 32 | none |
| `PaintVectors` (beam color etc.) | `material_passes.cpp:67` | 45 x 4 x 16 | none |
| Model names (`0x825F1878`) | `car_models.cpp:780, 792`, `scene_loaders.cpp:1339` | 45 | none |
| `GarageCameraPresets` | `camera_modes.cpp:3292` | 50 x 290 | none |
| `CarTires`, `CarWheels` (stock sizes; traffic at +45) | `wheel_setups.cpp:171-187`, `part_draws.cpp:2246` | 45 + 16 | none |
| `BodyKits`, `AeroSets` | `car_makers.cpp:417`, `stand_models.cpp:477` | 18 blocks x 2 | none (18+ read floats) |
| `CarOpenings` (lid, doors) | `stand_models.cpp:753` | 18 | none. Indexed by the scene record's block (`AnimCar`), not car id as `docs/game_data.md` says. |
| Dial lights `IsBlockSetA/B` | `model.h:366-369` | {1, 26, 28, 33, 36}, {10, 37} | code |
| Engine sounds (`kCarSounds`) | `scene_models.cpp:700-720` | 50 records (traffic 47); variants below block 18 | none |
| Cut-car blocks 19-22 | `hooks/unlock_cut_cars.cpp:111`, `cut_car_wheels` | | range |

### Hard-coded ids (quirks; addons match none of them)

2 and 43 twin toggle at the dealer (`car_dealer.cpp:800`); 4, 7, 12, 14
interior default (`tuning_tables.cpp:938`, `tuning_screen.cpp:159`); 8
price class (`tuning_machine.cpp:450`); 10 float gauge and no fifth
interior slot (`race_hud_object.cpp:581`, `tuning_machine.cpp:419`); 12
and 21 sticker win checks (`career_picks.cpp:282`); 14, 15 boot opens
(`tuning_commands.cpp:2463`); 18, 20, 22 two-tone paint
(`hooks/paint_swatches.cpp:104`); 0 sticker flag (`sticker_editor.cpp:405`);
traffic: plates 56, 64-68, 70 (`race_setup.cpp:382`), 64
(`race_update.cpp:122`), AI 66, 67, 70 (`ai_drivers.cpp:2502`).

## 3. What breaks with ids 72-32767

Verdicts: **ok** fine as is; **acc** needs the accessor; **side** needs the
sidecar save; **proto** needs a protocol or format change.

| Place | Verdict | Why |
|---|---|---|
| Car object, `CarBuild`, menu entries, `OnlineMatch`, replay struct fields | ok | u32. |
| `GetCarSpec`, `GetCarParts` | acc | Unchecked: reads past the tables. |
| `BlockOf`, `CarSpriteKind` | acc | Silently block 0 (RX7 model, sounds, pictures). |
| All by-block tables and asset ids | acc | Need an addon block range and per-block rows; asset ids need the addon archive's virtual ids. |
| TachFaces x 3, editor layouts, interior marks | acc | Unchecked reads of neighbors. |
| Inch-ups, aero pictures, `184 + id`, car pictures, sprite kind | acc | Checked; addons get nothing (0, -1) until given rows. |
| Name strings | acc | id 72-287 shows other cars' strings, then other text. |
| `Racers::Add` | acc | Refuses the car: no race. |
| List builders (dealer, car list, online pick) | acc | Loop 0-71 only. Lists hold 128 (dealer, car list) and 64 (online pick) entries, appends unchecked. |
| Unlock bits (save, `RewardsGrant` 38, list builders) | acc + side | Stock bits are 96 and 96+ are part bits; addons need a sidecar bitset by key. |
| Garage slots | side | Fits in u32, but the original game and ITC would read the spec past the table and crash. |
| Last results, course records | side | Same, and shown by id. |
| Career pick (+24) | ok | id % 4. |
| Event kind 31, reward 38, rival builds (data tables) | acc | Data holds stock ids; an addon there must be written in by key at load. |
| Replays (header, racers, name) | proto + side | Rebuilt from the local spec by id: another PC, or a missing or changed addon, gives another car (and inputs desync). |
| Online car message 13 | proto | Peer may not have the addon, or has it at another id; an old SBX peer would index past its table. |
| Online name guard `car > 71`, `kNoCarYet` 72 | ok if 72 stays reserved | |
| Leaderboard car column | proto | Other PCs show the int32 with their strings. |
| Hard-coded quirks | ok | |

## 4. Recommendation

### Id layout

| Ids | Use |
|---|---|
| < 0 | None (-1). |
| 0-71 | Stock: table 72's rows, stock tables, stock save. A patched `00000072.bin` with more than 72 records is cut to 72 (logged): ids past 71 are the registry's only. |
| 72 | Reserved, never assigned: online "no car yet". |
| 73-1023 | Reserved guard band, never assigned. Keeps a missed site from aliasing quietly: stock unlock words (72-95), the part bits (96+), the other cars' name strings (to 287) and short reads past 72-row tables. Any id here is a bug (log it). |
| 1024-32767 | Addons (31,744 ids). |

Assignment: keys sorted, each gets `1024 + FNV-1a-32(key) % 31744`,
linear probing on a clash. The same key gets the same id on every PC unless
it clashes, but nothing persisted or sent relies on that: saves, replays and
online carry the key.

Addon model blocks: block = the car's id (1024+). Stock blocks stay 0-44
(traffic at 45+ in `CarTires`/`CarWheels`), so a block of 1024 or more is
always an addon.

### Accessors (extension blocks hook in here)

A registry (`src/game/car_registry.*`) holds per addon id: key, base stock
id, spec record (8,432 bytes in guest memory), aero records (or "car 0's"),
a block record (asset bases from the addon archive's virtual ids, dial
ranges, cockpit point, paint vectors, model name, camera presets, stock
tire/wheel, body kits, openings, sound record), TachFaces x 3, editor
layouts, interior marks, inch-ups, pictures, name strings, sprite kind. A
row the addon leaves out comes from its base car.

| Accessor | Replaces | Sites |
|---|---|---|
| `CarSpecOf(id)` | `GetCarSpec` | `car_specs.cpp:252, 566` and wrapper `sub_820C9C38` (covers its 18 callers) |
| `GetCarParts(id)` | aero tables | `car_specs.cpp:495` (covers `tuning_commands.cpp:3731`, `stand_models.cpp:471`, `tuning_menu_pages.cpp:326`, `car_settings.cpp:1042`, `car_makers.cpp:405`, `tuning_machine.cpp:462`) |
| `CarModelBlock(id)` | `BlockOf` | `car_makers.cpp:111` (41 callers) |
| `CarSpriteKind(id)` | sprite table | `race_overlays.cpp:2158` |
| `IsCarId(id)` | `< 72` checks | `race_setup.cpp:525`, `online_room.cpp:593` |
| `ForEachCarId` + `CarUnlocked/UnlockCar(save, id)` | 0-71 loops, bit reads | `car_dealer.cpp:193`, `car_list.cpp:1714-1745`, `type12_car_pick.cpp:473`, `career_progress.cpp:340-343`; new-game and keep-cars (`save_data.cpp:490, 529`) |
| `CarTachFaces(id, hud)` | 3 tables | `race_hud_object.cpp:532, 1671, 2007` |
| `CarEditorLayouts(id)` | layouts, marks, inch-ups, pictures | `vinyl_editor.cpp:259`, `sticker_editor.cpp:323`, `tuning_menu_pages.cpp:224, 1426`, `tuning_commands.cpp:3216, 4197` |
| `CarPictureFrame(id)` | 4 copies of the map | `car_dealer.cpp:1119`, `car_list.cpp:814`, `type12_car_pick.cpp:201`, `garage_screen.cpp:1118` |
| `CarString(kind, id)` | `1647/1719/1791/1863 + id` | ~80 sites: `car_dealer` 15, `car_list` 9, `garage_screen` 8, `type12_car_pick` 5, and `after_race_menu`, `car_settings`, `kind6_menu`, `location_screen`, `online_ranking`, `online_room`, `power_graph`, `race_result_screens`, `replay_theater`, `rival_list`, `spec_sheet_pages`, `stand_models`, `type67_*`, `type8_*`. Addons get string ids past the last stock string by key, served by the string lookup (built: from 8192, `docs/modding.md`, "New text"). |
| Block accessors | by-block tables and asset ids | `car_models.cpp:313-341, 556-585, 780, 792`, `scene_models.cpp:700-720, 781, 831`, `scene_loaders.cpp:1339`, `model.h:362-369`, `race_camera.cpp:211`, `material_passes.cpp:67`, `camera_modes.cpp:3292`, `wheel_setups.cpp:171-187`, `part_draws.cpp:2246`, `car_makers.cpp:417`, `stand_models.cpp:477, 753`, the wheel pickers and `hooks/cut_car_wheels.cpp`, `hooks/unlock_cut_cars.cpp:111, 127` |
| Data-table ids | stock ids in BUILD 86-94 | At `DataTables::Load`: an addon manifest naming a rival build, event or reward by car key gets the id written in. |

Every raw table read by id or block should log once when it sees an id
of 72 or more, to catch missed sites.

### Sidecar save

One file per save, beside `TXR_DATA_1` in the same content package (it
travels with copies and deletes), written right after the stock file by the
`SaveGame::Write` hook (`sub_8228CEE8`) and read after `Read`
(`sub_8228CFA8`). The stock file is written from a copy with no addon ids
in it; the live save keeps them.

| Holds | Stock file gets |
|---|---|
| Format version; a hash of the stock image it was written with | |
| Addon garage cars: key, content hash, list place, selected, the 1,964-byte `SavedCar` (id as key, addon parts at level 0), the stand-in's slot and hash | A stand-in in the car's slot: the game's default car (id 0, the RX-7: `Car::Clear`, `race_setup.cpp` `ClearCar`, gives a car id 0; a new game has no starting car) on the addon car's record, so the list, its count and the selection are the live ones and the original game sees a valid garage. Garage capacity stays 50 in all. |
| Addon unlocks: keys | Bits 72-95 stay 0. |
| Last results and course record entries with addon cars: index, key | The base stock id. |
| Addon parts (fitted and owned) by garage slot and car: kind, key, content hash | Level 0 (the stock part); no owned bit past the stock map. |
| Entries for missing addons, kept as they are | The stand-in stays (they come back when the addon does). |

The rule: the stock file stays a save the original game reads on the
console or Xenia at all times: stock car ids, stock part levels and the
stock layout only (`launcher::car_saves::CheckStockSave` checks one; the
launcher tests write a save with addon cars and parts and check the stock
file with it). The game data file has no checksum or signature of its own
(none in `save_data.cpp` or `save_interface.cpp`); the content package's
signature is the storage device's job (`docs/storage.md`).

On load: an addon car whose key is installed goes back into its stand-in's
slot while that slot still holds the stand-in as written (hash); if the
player changed or sold the stand-in in the original game, the addon car
takes a free slot (the player's car stays), else it's parked. An entry
whose key isn't installed stays parked and the stand-in shows in its slot
(the game's default car, playable) until the package is back. If the stock
file no longer matches the hash, entries pointing into it (results,
records) are dropped. Every car and part parked is a visible fault, never a
quiet one and never a deletion: a notice at load and at the garage, the
log, and `parked_parts.xml` beside the mod list (the launcher's Mods tab),
naming the car, its slot and the part ([parts.md](parts.md), "Parked
parts").

### Replays and ghosts

- Keep the real key per racer: a small file beside the replay in its
  package (racer index, key, content hash), written by `Replays::Save`
  (`sub_8228D228`), read by `Replays::Load` (`sub_8228D370`) and
  `Replays::ReadEntry` (`sub_8228D4C8`).
- The replay file and its name carry the base stock id (the name stays
  short; the 40-byte format at `0x82011C54` isn't dumped, so a 5-digit id's
  fit is unchecked).
- Load: remap each key to the local id; a missing addon or a different
  content hash refuses the replay with a notice (a substitute car would
  desync the inputs).
- Ghosts are replays: the same trailer goes with the upload once ghosts are
  stored.

### Online

- A protocol version in the handshake (join answer or console info). With
  an older SBX peer, an addon car is sent as its base stock car.
- A new message before part A: (side, key, content hash). Part A carries
  the sender's local id or the base id; the receiver maps the key to its own
  id. Missing or different addon: the base car with stock tuning, or not
  ready with a notice (a decision to make). 72 stays "no car yet".
- Leaderboards: write the base stock id to `V<n>_C3`, or keep addon cars
  off the ranked time attack (decide; boards are shared with every PC).

### Risks

- A missed raw table read doesn't crash, it shows the neighbor's data: the
  guard band and the once-per-site log are the defense.
- `BlockOf` and `CarSpriteKind` fall back to block 0 for unknown ids:
  the accessors must not do the same for addon ids.
- Replays and online need the addon spec identical on both ends (content
  hash), or physics diverges.
- List appends past 128 entries (dealer, car list) and 64 (online pick):
  built as extensions (below, "Car lists past their room").
- Guest memory: 8,432 bytes of spec per addon, plus dealer entries of 8,448
  bytes each while the lists are open.
- Stock-id quirks aren't inherited: an addon "variant" of the SIL15 gets
  no float gauge unless given a flag.
- ITC (1,968-byte garage blocks) needs the same stock-image filter.
- `CarOpenings` is per block (rows 0-17): the docs say per car id; worth
  correcting in `docs/game_data.md`.

## Status

Built (milestone 6):

- **Ids and the registry** (`src/game/car_registry.*`; the rules and the
  package format, shared with the launcher and tests, in
  `src/launcher/car_addons.*`): ids as in "Id layout"; per car its key,
  package, base, content hash, spec record (in the content arena, made from
  the base's when table 72 loads; a car spec file past 72 records is cut to
  72), aero records, picture frame and unlock. Its model block is its id.
- **Rows:** the registry's cars get a row (or `per` rows) in every growable
  table a car or block has rows in, as table patches merged after every
  package's (`packages::PatchTables`), so they're the tables' last rows. A
  `TableRef` read at an index from 1024 (`id x per + k`) goes to them
  (`car_registry::AddonRow`, `table_refs.cpp`): TachFaces x 3, the editors'
  layouts, interior marks and every by-block table need no change at their
  sites.
- **Accessors:** `CarSpecOf` (and `Params::GetCarSpec`'s adapter),
  `GetCarParts`, `CarModelBlock`, `CarSpriteKind`, `IsCarId`,
  `ForEachCarId`, `CarUnlocked`/`UnlockCar`, `CarPictureFrame`,
  `CarString(kind, id)` (every name string site: maker, name, class, help;
  an addon's own new strings by key, else its base car's),
  `CarBaseId` (inch-ups, the stock wheel's and the aero pictures), and
  `CarModelAsset` for the model files (an addon's own new files by key,
  else its base block's) and `ModelAssetBlock` for the per-block code (sets a, b and c, the part slots, the interior and cockpit, the
  wheels, the team emblem, the dial lights, the engine sounds' variants, the
  SIL15 gauge and block 5 interior, the cut-car part fix). Converted sites:
  `Racers::Add`, the three list builders (no cap: "Car lists past their room"),
  reward 38, the ~60 string sites, the session room card. An addon id or
  block nothing registered, or an id in the guard band, logs once per site
  (`cars: ... read for car or block ...`).
- **Sidecar save** (`hooks/car_sidecar.*` over `launcher/car_saves.*`, at
  `SaveSlot::StartFile`): as "Sidecar save" above. The stock file is written
  from a copy (in the arena) with no addon content; `TXR_DATA_1.SBX` holds
  the garage cars (record, place, selected, the stand-in's slot), the
  results' and course records' keys, the unlocks and the addon parts by
  key (sidecar version 2; version 1 files still read). The stock file has
  the stand-in (car 0, the RX-7) in an addon car's slot. Cars whose addon is
  missing are parked in the sidecar with the stand-in showing and a notice;
  results and records come back only into the stock file they were taken
  from (its hash).
- **Replays:** the file and its name carry the base car; a key file beside
  it (`rep....SBX`: racer, key, hash; the header's four cars as 1000-1003).
  Loading one whose car is missing or another version fails as a damaged
  file would, with a notice.
- **Online:** `docs/online.md`, "Addon cars". **Leaderboards:**
  `docs/online.md`, "What's ranked".

Not built yet:

- The addon's own pictures in the car lists: they are frames of the lists'
  textures (`CarPictureFrame`), not files; an addon picks a stock frame.
  Its own engine sounds, wheels and part catalog (they go by the base block).
- Data-table ids: rival builds, events and rewards naming an addon car by
  key (written in at `DataTables::Load`).
- Hard-coded stock-id quirks stay stock-only (an addon variant of the SIL15
  gets no float gauge).

### Car lists past their room

John (2026-12-12): car lists scroll, no hard cap. The dealer's two lists,
the car list's three (`PanelSet`, also the two-player pick) and the online
pick's (`Type12CarList`) are a table of entry pointers (128; the online
pick 64) then a count, inside the game's objects. Built
(`game/car_entry_lists.*`): the count goes on past the table and the
entries past it live in an SBX-owned extension per list, keyed by the
list's address (no game memory moved). Every entry read in `car_list.cpp`,
`car_dealer.cpp`, `type12_car_pick.cpp` and `type8_panel_screen.cpp` goes
through `car_entry_lists::Entry`: an index inside the table (or before it,
as the original's page turn can read) reads the table word as the original
did, so stock lists are the original's; the builders append with
`car_entry_lists::Append`. The lists already scroll (first row, cursor and
count are 32-bit words); nothing else changed. Not run in game.
