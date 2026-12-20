# Car parts

How the game's tuning parts work (what a part is, how it's numbered,
owned, priced, applied to the physics and drawn, and how it travels in
saves, replays and online), every fixed limit for adding parts, and
milestone 7, the parts catalog (`docs/modding-plan.md`, "Example: car
parts"): what's built is in "Status (M7)" below; the package format is in
`docs/modding.md`, "Adding parts".

Sources: the native code in `sbx_pc/src/game` and `src/hooks` (file:line
below is from it), `docs/game_data.md` ("74-82: aero parts", "Car models:
sets a, b and c", "Part slots", "Parts record words, body kits and the
cut cars"), `docs/car_ids.md`, `docs/modding.md`. Offsets are decimal
unless written `0x`.

## Summary

- A part is a **level** (a small int) in the car's set-up, per kind: 11
  aero levels, the engine stage, 9 other performance levels, the tires'
  type and grade per axle, the wheels, a few interior and exterior words.
  The levels live in the car object at +1644 (`CarSetup`), inside the
  1,880-byte car head that the garage save, replays and the online car
  message all carry. Nothing names a part: a level means whatever the
  car's tables and models hold at that index.
- **Ownership** is bits: 480 per garage car (`SavedCar` +1900) and 480
  shared by the whole save (+104612: tires, wheels, seats, accessories,
  meters); **unlocks** are 480 more bits (+104552). The bit numbering is
  one map for all three, `kGroupRanges` (48 groups, 454 bits used).
- **Physics:** aero parts are per-car records in BUILD 74-82 (via
  `Params::GetCarParts`); the engine stages and tires are records in the
  car's spec (BUILD 72); every other performance part is a multiplier
  table in the code (`Vehicle::ApplyTuning`), the same for every car.
- **Models:** a part is a fixed slot in the car's model block (set a: 216
  part slots, the garage; set b: 17 loads, the race; set c: the cockpit).
  The levels become 13 "parts record words" (`SceneModelRecord::FromCar`),
  and each word picks a slot in a fixed run per kind (13 front bumpers, 8
  bonnets, 4 headlights...). Set a loads every slot of the block at once.
- **Menus:** the tuning shop's choice counts are code (`TypeCount`,
  `LevelCount`), its per-choice tables are fixed arrays in the screen
  object (5 front bumper types, 4 mirror types...), the type list draws
  at most 10 rows, prices are shares of the car's value.
- The stock data already has more room than the menus use (10 aero
  records per bumper kind, 11 owned bits, 13 model slots; the menu offers
  5), but no part can be added past the per-kind slot runs and bit groups
  without code, and none can be named or keyed.
- M7 design: a per-car `PARTS.xml` in a mod package; parts by key; levels
  past each kind's stock capacity assigned at load; model "places" from
  the free slots of the kind's run, served as new files by key; addon
  state (fitted and owned addon parts) in the sidecar save by key, the
  stock file getting a stock fallback level; physics through
  `GetCarParts`, `CopySpec` and `ApplyTuning` lookups; part keys in the
  online car messages and the replay key file; runs with a gameplay addon
  part fitted aren't ranked.

## Status (M7)

Built (not yet run in the game; launcher tests and the container build
pass):

- **Format and rules** (`launcher/part_addons.*`): `PARTS.xml` per car in a
  package (`MOD.xml` `<Parts>`), read by
  `launcher/mods.cpp` and listed by `--validate-mods` and the Mods tab.
  Gameplay or cosmetic is declared on every part. Levels are assigned by
  car and kind past the kind's full stock room (engine 16+: the turbo
  stages 11-15 stay unreachable; the 7-level kinds 7+; bumpers, skirts and
  spoilers 11+; bonnet 6+; mirrors, lights and fenders 4+; body kits 3+),
  in package then key order; a later package's part of the same car and key
  replaces an earlier one's.
- **The effect rows** (SBX-defined shared tables: engine tables,
  `Source="engine"` in TABLES.xml, `PartEngine` to `PartWeight`, rows level
  x 2 + engine, each kind's fields then a data point `point_rpm`,
  `point_power`, `point_width`; the same mechanism as the course tables,
  `launcher/engine_tables.h`): every performance kind's row by level, the
  stock values the native code's own tables (`launcher/part_tables.h`, which
  `vehicle_setup.cpp` and `vehicle.cpp` now read and `engine_tables.cpp`
  writes the stock rows from): engine stage_factor (turbo or NA row), idle_rise, inertia;
  intake torque, mass; exhaust torque, mass, curve_rise; nitrous mass,
  amount, factor; transmission mass, shift_time; drivetrain gear_rise,
  mass, braking, inertia; suspension mass, springs, anti_roll; brakes heat,
  strength, mass; weight braking, mass, ride_height. A table patch changes
  them for every car, `<Stock>` for one; a part's row is its `From`
  level's (with those changes) plus its own. The catalog reads the tables
  only when a package changed them (checked once, after the tables are
  placed); otherwise every read is the original's. Data points (`<Point Rpm
  Power|Torque Width>`) add to the torque curve of whatever engine stage the
  car has, the peak kept at exactly 1.0 (the game finds its peak by that
  value; the stage's torque grows instead).
- **Physics** (`game/part_catalog.*`): `Vehicle::ApplyTuning` reads a
  fitted addon part's or changed stock level's row instead of its frame
  table (`Pick`); with no package nothing changes (the rows are null and
  every read is the original's). Nitrous amount and factor
  (`Vehicle::SetUp`). `Car::Refresh`, after the original's copies: an
  addon engine part's stage record (its `From` stage's, `<Stage>` fields
  changed), the curve's data points, and the aero records of addon parts
  and changed stock parts (the `From` record by `Params::GetAeroPart`,
  then `<Aero>` fields). Engine heat, blow-off, backfire, the engine bay
  and cooler models, the blow-off sound, the tachometer face and the
  cockpit read an addon part as its `From`. Event conditions read the
  levels as they are (an addon part counts as fitted, and as past every
  stock level).
- **Models:** an addon part with `<Model>` files takes a free place in its
  kind's run (past the shop's stock choices, set a's stock file empty, as
  the cut cars' check), served by `CarModelAsset` for sets a and b;
  `SetParts` reads the places (`PartWords`). Without a model, or with no
  free place left (logged), it shows its `From`. Set c (the cockpit) shows
  `From`. An addon body kit uses its `From` kit's models and
  `BodyKits` row, its own record flags, and `Doors` for the door and mirror
  place (the stock kits' doors and mirrors).
- **Shop** (`game/tuning_addons.*`): an item's addon parts are choices
  after its stock ones: counts (`LevelCount`, `TypeCount`), price (flat or
  a share; default the `From` level's share), owned (the catalog, per
  garage slot), available (always), equip and store (the part's level over
  the choice number), the current choice, and the rows: a performance
  item's addon rows follow its last stock row (up to three; the engine's
  list scrolls, up to six), an aero item's until its ten rows are full; a
  row shows the part's name (`part.<car>.<key>.name`) or its number. Not in
  the shop yet: the bonnet, the differential, the tires (the wheels have
  their own lists: [wheels.md](wheels.md)).
- **Saves, replays, ranking:** below ("Saves", "Parked parts"); the run
  isn't ranked with a gameplay addon part fitted on the selected garage car
  (`Ranked::kAddonPart`); stock part changes are in the gameplay
  fingerprint (`packages::GameplayBaseline`).

Not yet (later steps): online message 41 (a peer's addon part keys; until
then a peer sees the stock part, level 0, as the stock save has it),
`--dump-parts`, scrolling past ten type rows, set a loading on demand,
interior parts, rival builds and rewards by key, part pictures.
The wheels are their own milestone: `docs/wheels.md`.

## 1. How parts work today

### The shop's categories and items

`TuningScreen::category` 0-6, `item` in the category
(`CategoryItemCount`, `tuning_screen.cpp:43`: 4, 5, 1, 3, 10, 8, 4). A
choice is a **level** (state 5, the level pages), a **type** (state 6),
the bonnet's choice (7) or an **option** (8: a color, compound or
kind). The set-up field is `CarSetup` (`race_setup.h:141`, at car
+1644). Names in the code that are guesses are marked "probably".

| Cat. | Item | Choices (`LevelCount`/`TypeCount`, `tuning_pages.cpp:581, 596`) | Set-up field (car +1644 +n) | Owned bits | Where owned | Unlock bits |
|---|---|---|---|---|---|---|
| 0 power | 0 engine | 10 levels | `engine_stage` (+8): spec stage 0-9 | 0-9 (NA, price class 1, 3) or 10-19 (turbo, classes 0, 2, 4) | car | same bits |
| | 1 intake (probably cooling: lowers engine heat, picks the cooler pieces) | 7 levels | `intake_level` (+16) | 20-26 (NA) or 27-33 (turbo) | car | same |
| | 2 (code: `computer_level`; probably the exhaust: its type picks the muffler model, level 3+ backfires) | 7 levels + types | `computer_level` (+24), type `unknown_20` (+20) | 34-40 | car | 34-40 |
| | 3 nitrous | 7 levels | `nitrous_level` (+28) | 41-47 | car | 41-47 |
| 1 power train | 0 transmission | 7 | `transmission_level` (+32) | 48-54 | car | yes |
| | 1 drivetrain | 7 | `drivetrain_level` (+36) | 55-61 | car | yes |
| | 2 suspension | 7 | `suspension_level` (+40) | 62-68 | car | yes |
| | 3 brakes (+ a caliper row) | 7 | `brake_level` (+48), caliper `unknown_44` (+44) | 69-75 | car | yes |
| | 4 differential | 10 (3 types x 3 levels) | `differential_type`/`_level` (+52, +56) | 76-79, 81-83, 85-87 | car | same |
| 2 body | 0 weight reduction | 7 | `weight_level` (+60) | 88-94 | car | yes |
| 3 tires | 0 both, 1 front, 2 rear | 5 grades x 3 compounds (types 1-3) | `front/rear_tire_type`, `_grade` (+64-76) | 95 + grade + 4 x compound (96-107; 95 stock) | **save** | any of the three per grade |
| 4 aero | 0 front bumper | 5 types | `aero_levels[0]` (+96) | 108-112 (group 108-118) | car | no |
| | 1 side skirts | 5 | `aero_levels[1]` | 119-123 (119-129) | car | no |
| | 2 rear bumper | 5 | `aero_levels[2]` | 130-134 (130-140) | car | no |
| | 3 rear spoiler | 5, or 6 with block 2 +120 set (the extra type is "none": level -1, 5 kg off the rear) | `aero_levels[3]` | 141-145 (141-151) | car | no |
| | 4 bonnet | 5 types x 2 choices | `aero_levels[4]` (type), `[5]` (kind: nonzero reads table 79) | 152-156, 158-162 | car | no |
| | 5 mirrors | 4 | `aero_levels[6]` | 170-173 | car | no |
| | 6 headlights | 4 | `aero_levels[7]` | 174-177 | car | no |
| | 7 tail lights | 4 | `aero_levels[8]` | 178-181 | car | no |
| | 8 over fenders | 4 | `aero_levels[9]` | 182-185 | car | no |
| | 9 body kit | 2 or 3 (3 with two kits in table 82) | `aero_levels[10]` | 186-188 | car | 186-188; 187 shows the item |
| 5 exterior | 0 wheels | 17 brands x up to 38 | `front/rear_wheel`, `_inch_up` (+80-92) | 189 + wheel number (189-367) | **save** | no |
| | 1 (2 options, 200 each) | | `unknown_140[1]` (+144) | 389-390 | car | no |
| | 2 (3 types, free) | | car options byte 0 (car +1568) | none (all owned) | | no |
| | 3 (4 types, 50) | | `unknown_140[2]` (+148) | 391-394 | car | no |
| | 4 paint, 5 light kits, 6 vinyl, 7 stickers | editors | car +0-11, slots (car +1584), decals | none | | |
| 6 interior | 0 seats (5 types, with colors; 10 kg off the front) | 5 | `unknown_152`, `unknown_156[0]` (+152, +156) | 395-399 | **save** | no |
| | 1 (4 types, 100 each; probably the steering wheel) | 4 | `unknown_156[1]` | 400-403 | car | no |
| | 2 (6 types, free) | 6 | `unknown_156[2]` | 404-409 | car | no |
| | 3 accessory / meters | 4 accessories; meters 4 kinds x 5 variants in 5 slots | `unknown_168`, `+172`, `slots_176[5]` | accessories 435-438; meters 411-434 | **save** | no |

Sources: `tuning_tables.cpp` (`GetPrice` :28, `GetCurrentChoice`,
`GetChoiceFlag`, `IsItemAvailable`, `LoadUnlockedParts` :338,
`LoadCurrentChoices` :429, `SetPrices` :660, `LoadOwnedParts` :775,
`StoreToGarageCar` :954, `EquipChoice` :1141), `StoreOwnedParts`
(`tuning_menu_input.cpp:781`), `TuningScreen::SetUp`
(`tuning_machine.cpp:427`).

Worked out here (worth folding into `docs/game_data.md`):

- Block 2 +120 (a "0 or 1, not worked out" word) gives the rear spoiler
  menu its sixth type, "no spoiler" (`has_sixth_type`,
  `tuning_machine.cpp:474`; level -1; `TuneAero` takes 5 kg off the rear).
- Aero record +24 (the "flag"): on a spoiler, bit 0x1 is an adjustable
  wing (the car settings' page 17, `HasWing`, `car_settings.cpp:1036`;
  the Z33's spoilers 3 and 4); on a body kit (table 82), 0x1 keeps the
  car's bonnet, 0x2 its spoiler, 0x4 an adjustable wing, 0x8 shows the
  kit in parts word 6 (`car_makers.cpp:402`, `stand_models.cpp:449`).
- Engine stages 11-15 (indices 10-14, the turbo kits of the ten NA cars)
  are never reached: power item 0 offers levels 0-9 only, and the stage
  is the level (`CopySpec`, `car_specs.cpp:394`).
- Tires: the shop sets grades 0-4 and types 1-3 (`StoreToGarageCar`), so
  of the 21 tires a side the shop reaches 13 (tire 0 and types 1-3 grades
  1-4); grade 5 and type 4 only through rival builds.

### Numbering: bits and groups

One bit map serves the per-car owned bits, the shared owned bits and the
unlock bits. `kGroupRanges` (`data_load.cpp:102`) is the game's list of
48 groups (`Defaults::Init` builds a 15-word mask per group at
`0x826B2D60`); groups nest (0 is 1 and 2; 12 is 13-15...). Reward kinds
0-37 (`Rewards::Grant`, `career_progress.cpp:325`, first bits
`kPartFirstBit`, :313) are the same groups: kind k grants bit `first +
arg` (and the turbo row's or the other compounds' twin bits). Kind 25 sets
187 and 188 (the body kits).

| Bits | Group | | Bits | Group |
|---|---|---|---|---|
| 0-19 | engine (0-9 NA, 10-19 turbo) | | 152-169 | bonnet (152-157 type, 158-163 second choice, 164-169 unused) |
| 20-33 | intake (20-26, 27-33) | | 170-185 | mirrors, headlights, tail lights, fenders (4 each) |
| 34-47 | power 2, nitrous (7 each) | | 186-188 | body kit |
| 48-75 | transmission, drivetrain, suspension, brakes | | 189-388 | wheels (numbers 0-178 at 189-367; 368-388 unused) |
| 76-87 | differential (3 x 4) | | 389-394 | exterior 1, 3 |
| 88-94 | weight | | 395-409 | interior 0-2 |
| 95-107 | tires (95 stock; 4 per compound) | | 410-434 | meters (5 x 5) |
| 108-151 | front bumper, skirts, rear bumper, spoiler (11 each) | | 435-453 | accessories (435-438 used) |

Bits 454-479 of the 15 words are in no group. The first bit of each group
is the stock choice: the defaults (`kUnlockedRanges`, at `0x826B2D24`)
set each group's first bit, and a new garage car's owned bits start as
that set (`car_makers.cpp:107`); a new game copies it, less a left-out
mask, into the save's shared bits (`save_data.cpp:484-489`) and a new-game
set into the unlock bits (:477).

Note the per-car groups are sized for the data, not the menu: 11 bits per
bumper kind (levels 0-10, table 74-77's 10 records), 6 for the bonnet
type, 4 for mirrors and fenders (tables 80, 81: 3 records), 3 for the
body kit (table 82: 2 records). The wheels' 200 bits hold 179 wheel
numbers.

### Where the state lives

| What | Where | Width | Travels with |
|---|---|---|---|
| Fitted levels | `CarSetup` +0 to +235 (car +1644 to +1879): every level, wheels, tires, interior words, meter slots | i32 / u32 each | the garage save (`SavedCar` +0, 1,880 bytes), every replay racer (1,880 bytes), the online car message 13 (`online_room.cpp:2553`, `type12_screens.cpp:1203`), rival builds (`CarBuild`, `race_setup.cpp:436-470`) |
| Derived records | `CarSetup` +244 on: the spec blocks, the engine stage, the tires, wheels, paints, aero records (`aero_parts[6]`, `body_kits[2]`) | | rebuilt by `Car::Refresh` from the local tables, never stored |
| Owned, per car | `SavedCar::owned_parts[15]` (+1900, `save_data.h:340`) | 480 bits | the garage save only |
| Owned, shared | `SaveData` +104612, 15 words (`save_data.h:413`) | 480 bits | the save only |
| Unlocked | `SaveData` +104552, 15 words (`save_data.h:412`) | 480 bits | the save only |
| Car value (base price) | `SavedCar::value` (+1896) | i32 | the save |

The tuning screen copies levels, owned and unlocked flags into its own
tables (`TuningPartTables`, `car_makers.h:115`) at set-up and writes them
back when leaving (`TuningScreen::Leave`: `StoreToGarageCar` then
`StoreOwnedParts`); owned bits are only ever set.

### Listing and prices

- Counts: `CategoryItemCount` (`tuning_screen.cpp:43`), `LevelCount`
  (`tuning_pages.cpp:581`: 10, 7, 7, 7; 7 x 4 then 10; 5),
  `TypeCount` (:596: aero 5, 6 for the spoiler, 3 or 2 for the kit, 4
  for items 5-8; exterior 3, 4; interior 5, 4, 6). No data says how many
  parts a car has: every road car gets the same counts, and a type whose
  model the car lacks is offered anyway (the slot is empty, nothing is
  drawn; the aero menu dims only the items a body kit takes,
  `SetAeroAvailability`, `tuning_menu_pages.cpp:325`).
- Per-choice tables: fixed arrays in the screen object, e.g. `aero[3]`
  of `TuningPartItem<5>`, `aero_5_to_8[4]` of `<4>`, `aero_9` of 3,
  `power_prices[5][10]`, `wheel_prices[17][38]` (`car_makers.h:117-184,
  330-333`). The getters index them unchecked.
- Rows: the level and type pages draw their rows as children 5-14 of a
  movie node (`tuning_commands.cpp:4260, 5015`...): 10 rows; past 8 the
  scroll arrows show (:3327, :5033). The level pages scroll through a
  window (+25100); the type rows are drawn at child `type + 5`, so a
  type past 9 has no row. Type rows are labeled "stock" (377) and string
  380 with the type's number: parts have no names. The aero type page
  shows a picture per car, row and item (`kAeroPictureTables`,
  `tuning_commands.cpp:4083`, 18 tables of 4 x 10 texture entries, by
  `kAeroPictureTableOfCar[23]`, :4176; probably the maker logos).
- Prices (`SetPrices`, `tuning_tables.cpp:660`): shares of the garage
  car's value. Engine levels 0.33-3.0 of it (level 3 the value itself),
  intake 0.05-0.6, the others' rows 0.03-1.5, tires 0.08-0.42 by grade
  and compound, every aero type 2% (the bonnet's second choice 4%), body
  kits 50%; wheels 50 each, exterior and interior items flat (0, 50, 100,
  200). The price class (`tuning_machine.cpp:445-455`): 0 turbo, 1 NA, 2
  turbo rotary, 3 NA rotary, 4 car id 8 (Z32).
- Value and resale (`GarageScreen::CarValue`, `garage_screen.cpp:705`):
  each owned per-car bit 1-453 adds the base price x its
  `PartValueShares` row (`kPartShareRanges`, :674; the aero bits share
  one row a kind); the sale gives back half the base price plus a fifth
  of that, by distance.

### How a part changes the physics

`Car::Refresh` (`car_specs.cpp:562`) rebuilds the derived records from
the levels; `Vehicle::SetupFromCar` then `Vehicle::ApplyTuning`
(`vehicle_setup.cpp:965`) apply them.

| Parts | Data | Read by |
|---|---|---|
| Engine stage | the spec's 16 stages (204 bytes each, BUILD 72) | `CopySpec` (`car_specs.cpp:389`): stage = level; `TuneEngine`: stage factor, idle, inertia, front mass by cylinders (code tables `kTurboStages`, `kNaturalStages`, `kStageIdleRise`, `kStageInertia`, `vehicle_setup.cpp:606-609`); a turbo's blow-off from stage 8 (`vehicle.cpp:1287`); engine heat (`vehicle.cpp:936`) |
| Tires | the spec's 21 front and 21 rear (92 bytes) | `GetTire` (`car_specs.cpp:265`): index (type - 1) x 5 + grade; `InchUp` for bigger rims |
| Wheels | table 73 (178 x 48 bytes), the spec's stock wheel | `Car::Refresh`; `TuneWheels`: 3 kg off, + the inch-ups |
| Intake, power 2, nitrous, transmission, drivetrain, suspension, brakes, differential, weight | code tables, 7 entries a part (10 for the stages, 4 for the differential), separate NA and turbo rows for the engine side (`vehicle_setup.cpp:606-632`): torque, mass, shift times, gear rise, inertia, spring and anti-roll stiffness, brake strength and heat, ride height | `ApplyTuning`'s `Tune*` (:653-850): each writes its table to its frame and reads it **by level, unchecked** (a level past the table reads the frame or the stack, as the original); the nitrous amount and factor by level in `Vehicle::SetUp` (`vehicle.cpp:1309`); backfire from power 2's level 3 (`vehicle.cpp:1282`); `unknown_152` (seats) 10 kg off the front |
| Aero | BUILD 74-82, per road car (records a car: 10, 10, 10, 10, 6, 6, 3, 3, 2) | `Params::GetCarParts` (`car_specs.cpp:505`: 9 pointers, record bytes 280/280/280/280/168/168/84/108/72 a car), `CopyAeroParts` (:413) by level; `TuneAero` (`vehicle_setup.cpp:852`): weights, drag, lift; the body kit's record widens the tracks; with a kit, parts 3 and 4 only by its flags. Cars whose block 2 +131 is nonzero (rivals, CON_X, traffic) read car 0's records and skip `TuneAero` |

The aero tables are archive files (gameplay ids, in the fingerprint). The
effect tables are not image data: the original builds each one on its
frame, entry by entry, from pooled float constants (0x82000A20-0x82002C9C)
that other levels, other tables and other functions share (one 1.05 serves
both stage tables' levels 1 and 2), so no TABLES.xml table can hold them
and no package can change them ("Step 1: what is data" below).

### How a part's model is found

`SceneModelRecord::FromCar` (`car_makers.cpp`) turns the levels into the
scene record's 13 parts words (`SetParts`, :376):

| Word | From | Set-a slot (`CarParts::SlotOf`, `scene_loaders.cpp:659`; asset `893 + 226 x block + slot`) | Run |
|---|---|---|---|
| 0 | front bumper level | word | 0-12 |
| 1 | intake level | 13 + 7 x word 0 + word 1 (coolers) | 7 per front bumper |
| 2 | rear bumper | 104 + word | 13 |
| 3 | side skirts | 117 + | 13 |
| 4 | spoiler (13: none) | 130 + | 13 (0-12) |
| 5 | bonnet type | 143 + | 8 |
| 6 | the body kit shown (flag 0x8), else 0 | doors 151 + w6, 154 + w6 | 3 a side |
| 7 | mirrors | 157 + 4 x w6 + w7, 169 + 4 x w6 + w7 | 4 a kit, 3 kits, a side |
| 8 | headlights | 181 + | 4 |
| 9 | tail lights | 185 + | 4 |
| 10 | fenders | 190 + | 6 |
| 11 | engine stage | 196 + (engine bay) | 15 |
| 12 | power 2's type | 211 + (mufflers) | 5 |

The cabin is slot 189. With a body kit (level 10) the kit's
`BodyKits` row (block x 2 + kit - 1, blocks 0-17) replaces words 0, 2, 3,
10 and, unless its flags keep them, 4 and 5; the stand's preview uses
`AeroSets` the same way (`stand_models.cpp:449-484`).

- **Set a** (garage, own allocations): `CarParts::LoadSetA`
  (`scene_models.cpp:783`) loads all 216 slots of the block at once
  (`CarPartsLoads::kParts`, `scene_loads.h:283`), so the shop switches
  parts without loading; `SceneParts::Build` (`load_poll.cpp:112`) picks
  each kind's slot from the words.
- **Set b** (race, shared load buffer): `LoadSetB` (:833) loads only the
  17 picked slots (`SetBAsset`, :808: the same runs, offset by the set's
  layout).
- **Set c** (cockpit): bonnet, door, mirrors, headlights, fenders by the
  cockpit record's words, filled from the aero levels in `SetInterior`
  (`car_makers.cpp:327`).
- Interior (set a/b +217-222, one file each): seats, steering wheels,
  roll cages and meters are shapes inside those files, picked by name
  lists (`InteriorNames`: 4 seats, 4 steering wheels, 4 roll cages, 22
  meters).
- Wheels: generic, `586 + 3i` (i 0-99, aftermarket 36-99); a wheel
  number's model from table 73's +40 (`first_wheel_of_model[100]`,
  `car_spec.h:528`) and the stand's own `kWheelModels[179]`
  (`stand_models.cpp:492`).
- Engine sounds: the variant by word 11 (`kSoundVariantOf[10]`,
  `scene_models.cpp:697`; stage 9 at most).
- A word whose slot is empty draws nothing. `--unlock_cut_cars` already
  checks a slot's file size and falls back to the stock word
  (`hooks/unlock_cut_cars.cpp:52, 122`): the template for "only offer what
  has a model".
- An addon car's model files are its package's new files
  `CARS/<KEY>/A/<n>` (`CarModelAsset`, `car_registry.h`), else its base
  block's, so its part slots are files by place already.

### Saves, replays, online, events, ranking

- **Saves:** levels in the car head, owned bits per car and shared,
  unlocks. An addon car's whole `SavedCar` goes to the sidecar
  (`TXR_DATA_1.SBX`); its parts are its base car's (`car_ids.md`,
  "Status").
- **Replays and ghosts:** each racer's 1,880-byte car head holds the
  levels; the race is rebuilt from the local tables. Addon cars are keyed
  in the replay's key file.
- **Online:** message 13 carries the set-up's first 236 bytes (every
  level); the peer rebuilds from its own tables 72-82 and code tables.
  Owned bits never travel. Message 40 carries an addon car's key and
  content hash; a missing or different addon car can't ready up
  (`docs/online.md`, "Addon cars").
- **Events and rewards:** event conditions read levels (kind 41 no
  tuning, 48 any aero fitted, 49 the spoiler, 50 stock tires, 52
  nitrous; `race_event.cpp:568-660`); rival builds (`CarBuild`, BUILD 94)
  hold levels; rewards 0-37 set unlock bits by group.
- **Ranking:** ranked only while the gameplay fingerprint is the stock +
  `PATCH_DATA` one (BUILD 72-96 included, so a package changing table
  74-82 unranks every run) and the car is stock (`docs/online.md`,
  "What's ranked").

## 2. Fixed limits

| Limit | Where | What it stops |
|---|---|---|
| 480 owned bits a car, 454 mapped, 26 free (454-479) | `SavedCar::owned_parts[15]` (`save_data.h:340`), `kGroupRanges` (`data_load.cpp:96-102`), `kPartBits = 454` (`garage_screen.cpp:683`) | Any new owned bit for a stock car; the stock save can't hold more |
| 480 shared owned bits, 480 unlock bits | `save_data.h:412-413` | Same, for tires, wheels, seats, accessories, meters; unlocks |
| Bits a kind: bumpers, skirts, spoiler 11; bonnet 6 + 6; mirrors, headlights, tails, fenders 4; body kit 3; engine 10; others 7; tires 4 a compound; wheels 200 | `kGroupRanges`; `LoadOwnedParts`/`StoreOwnedParts` hard-code the first bits (`tuning_tables.cpp:775-885`, `tuning_menu_input.cpp:781-860`); `kPartFirstBit[38]` (`career_progress.cpp:313`) | Levels past the group alias the next kind's bits |
| Set-up words: 11 aero levels, one word per other kind | `CarSetup` (`race_setup.h:141-172`), 236 bytes in the car head | A new kind of part has no word: the head ends at set-up +235, right after the meter slots (`unknown_236` is past it) |
| Menu items a category: 4, 5, 1, 3, 10, 8, 4 | `CategoryItemCount` (`tuning_screen.cpp:43`) | New kinds in the menu |
| Choices an item | `LevelCount`, `TypeCount` (`tuning_pages.cpp:581-610`) | More parts than the stock counts |
| Per-choice arrays: aero 5 (6, 5 x 2, 4, 3), power 10/7, train 7/10, tires 5 x 3, exterior 2/3/4, interior 5/4/6, accessories 8, meters 8 x 5, wheels 17 x 38 | `TuningPartTables` (`car_makers.h:115-184`), `TuningScreen` (:330-333), in a guest object | Past them the getters read the next field (unchecked) |
| Type and level rows: 10 (children 5-14), window scroll only on the level pages | `tuning_commands.cpp:4260, 4884, 5015, 5107, 5177`; `ShowTypeRows` draws at `type + 5` | An 11th type has no row |
| Type labels: "TYPE n" (string 380) | `ShowTypeRows` (`tuning_commands.cpp`) | Part names |
| Aero pictures: 18 tables x 4 rows x 10 items, 23 car ids | `kAeroPictureTables` (`tuning_commands.cpp:4083, 4176`) | Pictures past type 4, other cars |
| Aero records a car: 10, 10, 10, 10, 6, 6, 3, 3, 2 | `GetCarParts` record bytes (`car_specs.cpp:506`), BUILD 74-82, 23 road cars | Levels past them read the next car's records |
| Engine stages: 16 a car (10 offered) | `CarSpec::stages[16]` (`car_spec.h`), `CopySpec` (`car_specs.cpp:394`) | Stage 16+ reads the tires |
| Tires: 21 a side (4 types x 5 grades + stock) | `CarSpec::front_tires[21]`, `GetTire` (`car_specs.cpp:265`) | |
| Performance part effects: 7 (10, 4) entries, built on the frame from shared pooled constants | `vehicle_setup.cpp:606-632`; read by level unchecked | Any level past them; no package can edit them (no image table) |
| Body kits: 2 a block | `BodyKits`, `AeroSets` (36 rows, row = block x 2 + kit - 1; growable, but a third kit of block b is block b + 1's first row) | A third kit on a stock car |
| Parts record: 13 words; spoiler word 13 is "none" | `PartsRecord` (`scene_loads.h:294`), `SetParts` (`car_makers.cpp:376`), `BuildParts` (`load_poll.cpp:112`) | A new kind has no word |
| Set-a slot runs: 13 front bumpers, 7 coolers each, 13 rear bumpers, 13 skirts, 13 spoilers (0-12), 8 bonnets, 3 doors, 4 x 3 mirrors, 4 headlights, 4 tails, 6 fenders, 15 engine bays, 5 mufflers | `PartSlot` (`scene_loaders.cpp:659`), `kWordSlots` (`hooks/unlock_cut_cars.cpp:52`) | A word past its run is the next kind's slot |
| Set a: 216 part slots loaded at once a block | `CarPartsLoads::kParts` (`scene_loads.h:283`), `LoadSetA` (`scene_models.cpp:783`); CarParts is 106,016 bytes of guest memory | More variants than the runs; garage load time and memory grow with every variant |
| Set b: 17 loads, the same runs; set c: bonnet 13, door 1, mirrors 12, headlights 4, fenders 13 | `SetBAsset` (`scene_models.cpp:808`), `CarInterior::LoadSetCBody` | Same |
| Model ids: 226 / 197 / 55 per block | `car_models.cpp:101-102` | A stock car's extra variant needs a new id (or an empty slot) |
| Interior variants: 4 seats, 4 steering wheels, 4 roll cages, 22 meters (shapes in one file) | `InteriorNames` (`0x825F2814`, `second_set.cpp`) | New interior parts need the file edited and the list grown |
| Wheels: 179 numbers (17 brands, `kFirst`), 178 table-73 records, 100 model slots (64 aftermarket), 100 models, 38 a brand, 200 bits | `WheelNumber` (`tuning_screen.cpp:50`), `TestAndSetWheelFlag` (`tuning_menu_pages.cpp:354`), `SetWheelListEnd` (`tuning_pages.cpp:634`), `first_wheel_of_model[100]`, `kWheelModels[179]` (`stand_models.cpp:492`), `UpdateListDots` (38 dots) | New wheels |
| Engine sound variants: stage 0-9 | `kSoundVariantOf[10]` (`scene_models.cpp:697`) | |
| Inch-ups: 23 car ids | `kInchUps` (`tuning_menu_pages.cpp:222`) | |
| Car value: `PartValueShares` 86 rows by bit range | `kPartShareRanges` (`garage_screen.cpp:674`) | Addon parts add nothing to the resale |
| Online: EOS P2P drops messages over 1,170 bytes | `docs/online.md` | How many part keys fit one message |

## 3. Design: the parts catalog (M7)

### Goals and rules

- Same rules as the car registry: **packages name parts, the loader
  assigns numbers**; nothing persisted or sent relies on an assigned
  level or slot; saves, replays and online carry keys.
- The stock save stays a stock save: a car with an addon part is written
  with a stock fallback level; the addon state goes to the sidecar by
  key. A missing part's package falls back to stock and its state is
  parked, as for cars.
- Per car (no shared-parts layer): a part belongs to one car (stock label
  or addon car key). Wheels, the one generic kind, are a separate,
  later registry.
- Stock behavior is bit-for-bit unchanged for stock levels; only levels
  the catalog assigned take the new paths.
- Gameplay parts (any physics) block play with a peer who lacks them and
  keep the run off the leaderboards; cosmetic parts never block.

### The package format

The design sketch as first written; the built format (`Gameplay`, `From`,
no `Fallback`) is in `docs/modding.md`, "Adding parts".

`MOD.xml` names a parts file per car, like `<Car>`:

```xml
<Mod Id="z33_aero" Name="Z33 aero" Version="1.0">
  <Parts Car="Z33" Path="CARS/Z33/PARTS.xml"/>
  <Parts Car="Z33_LIGHT" Path="CARS/Z33_LIGHT/PARTS.xml"/>   an addon car's, by key
  <Strings Path="STRINGS"/>
</Mod>
```

An addon car's `CAR.xml` may name its parts file too (`<Parts
Path="PARTS.xml"/>`). `PARTS.xml`:

```xml
<Parts>
  <Part Key="VOLTEX_FB" Kind="front_bumper" Fallback="0" Price="0.03" Value="0.02"
        Picture="28" Unlocked="true">
    <Aero front_weight="-1.5" rear_weight="0" front_lift="-0.18" rear_lift="0"
          drag="0.97" side_drag="0.98"/>             table 74's record, by field name
    <Model Set="A" Path="MODELS/fb_voltex_a.bin"/>
    <Model Set="B" Path="MODELS/fb_voltex_b.bin"/>
    <Model Set="A" Piece="cooler" Level="0-6" Path="MODELS/cool_voltex_a_{level}.bin"/>
  </Part>
  <Part Key="TITAN_WING" Kind="rear_spoiler" Fallback="2" Cosmetic="false">
    <Aero ... wing="true"/>                           flag 0x1: the adjustable wing
    <Model Set="A" Path="..."/>
  </Part>
  <Part Key="STAGE_11" Kind="engine" Fallback="9">
    <Stage From="9" max_rpm="8200" torque="410" .../> a spec stage record, from a stock one
    <Show Stage="9"/>                                  engine bay model and sound as stage 9
  </Part>
  <Part Key="RS_BRAKES" Kind="brakes" Fallback="6">
    <Effect From="6" strength="1.8" heat="260" mass="1.0"/>   the code table's row, by field
  </Part>
  <Stock Kind="front_bumper" Level="3" Hidden="true"/>       a stock part taken off the menu
  <Stock Kind="front_bumper" Level="2">                      a stock part's stats changed
    <Aero front_lift="-0.2"/>
  </Stock>
</Parts>
```

- `Key`: 1-32 letters, digits, `_`, `-`, `.`; unique within the car.
  32, not 64, so a part's key fits the online message (below). A part's
  full name is `<car key>/<part key>`.
- `Kind`: one of the catalog's kinds (the table in section 1: engine,
  intake, exhaust, nitrous, transmission, drivetrain, suspension, brakes,
  differential, weight, tire, front_bumper, side_skirts, rear_bumper,
  rear_spoiler, bonnet, mirrors, headlights, tail_lights, fenders,
  body_kit; later seats, steering, wheels).
- (Built: no `Fallback`; the stock save always gets level 0, the stock
  part, and a part plays and shows as its `From` while cosmetic.)
- `Price` / `Value`: shares of the car's value, as the stock prices are
  (or `Price="flat:200"`); `Value` adds to `CarValue`.
- Physics by kind: `<Aero>` (tables 74-82's fields), `<Stage>` (an engine
  stage record, `From` a stock stage), `<Tire>` (front and rear records,
  `From` a stock tire), `<Effect>` (the code table row of its kind, `From`
  a stock level). `Cosmetic="true"` with no physics element: the part
  plays as its `Fallback` level (its record is the fallback's).
- `<Model>`: files by path, made new files by key
  (`PARTS/<car>/<part>/<set>[/<piece>]`, "New files" in `docs/modding.md`);
  a kind's pieces: front bumpers have 7 coolers, mirrors a left and right
  in set a, doors for a body kit. A set left out shows the fallback's.
- Names: new strings by key, `part.<car>.<part>.name` and `.help`
  (default: the type's number, as now).
- `<Stock>`: changes a stock part of the car (hide it, or edit its
  physics fields), merged per field in load order like table patches.
  This is the per-field way to edit BUILD 74-82 instead of replacing the
  whole archive file.

### Levels and places (assigned at load)

Each car's catalog, per kind: the stock parts (from the tables, the
model slots and the menu counts) then the addon parts in a fixed order
(by package `Id`, then key, as new files are).

- **Level**: an addon part gets the first level past the kind's **stock
  capacity**, the larger of its records and its owned bits (bumpers,
  skirts, spoiler 11+, bonnet 6+, mirrors, headlights, tails, fenders
  4+, body kit 3+, engine 16+, the 7-level kinds 7+, differential 10+,
  tires grade 5+). So a level tells by itself whether it's stock (it has
  stock bits and records) or the catalog's, and stock bits never alias
  an addon part. The menu shows the stock choices it shows today, then
  the addon parts.
- **Place**: the model slot an addon part draws from, a free place in
  its kind's run: a place no stock level reaches through the menu and
  whose stock file is empty (by size, as `CutCars_PartWord` does). The
  RX7 has 7 free front bumper places; an addon car has every place. The
  catalog turns levels into words in `SetParts`/`SetInterior` (level ->
  place; stock levels are their own place) and `CarModelAsset` serves an
  addon part's file at its place, for sets a, b and c. A kind with no
  free place left: the part loads without a model (logged, listed by
  `--validate-mods`), or, later, set a loads on demand (step 9).

### The engine side

`launcher/part_addons.*` (the format and rules, shared with the
launcher and tests, as `car_addons.*`) and `game/part_catalog.*` (built
at `packages::Prepare` after the car registry). Per car: its stock
counts, the addon parts (key, package, kind, level, place, fallback,
content hash of its gameplay fields, prices, records, model keys, string
keys). Accessors:

| Accessor | Used at |
|---|---|
| `PartCount(car, kind)`, `PartAt(car, kind, choice)` | `LevelCount`/`TypeCount`, the menu's rows |
| `PartOfLevel(car, kind, level)` | every hook below; nullptr for a stock level |
| `PartPlace(car, kind, level)` | `SetParts`, `SetInterior`, the stand's `AeroSets` preview |
| `PartAsset(set, block, slot)` | `CarModelAsset` |
| `CarPartsBlock(car)` | `GetCarParts`: the car's 9 tables, stock records then addon records, in the content arena (little-endian, as the files, so the getters swap them as now) |
| `PartStage(car, level)`, `PartTire(car, type, grade, rear)`, `PartEffect(kind, car, level)` | `CopySpec`, `GetTire`, `ApplyTuning` |

### Physics hooks

- Aero: `GetCarParts` (`car_specs.cpp:505`) already is the one accessor;
  a car with addon aero parts gets pointers into its arena block. Nothing
  else changes: `CopyAeroParts`, `TuneAero`, the body kit count and flags
  read through it. A third kit's door and mirror words come from the
  part (`<Doors Place="1"/>`, else the stock kit's).
- Engine and tires: `CopySpec` (:389) and `GetTire` (:265) ask
  `PartStage`/`PartTire` for a level past the spec's (16 stages, grade
  5+). Engine-bay word, engine sound variant, blow-off and the interior's
  stage class take the part's `Show Stage`.
- The code-table kinds: in `ApplyTuning`, a catalog level reads its
  kind's row from the part (`<Effect>`) instead of the frame table. Stock
  levels keep the original's frame writes and unchecked reads. The stock
  rows are code, not image data (step 1, below), so `<Effect From="n">`
  copies the stock row from the native code's values.
- Nitrous amount and factor (`vehicle.cpp:1309`), backfire (:1282):
  the same lookup.
- Event conditions read levels as they are (any nonzero level is
  "fitted"); rival builds and rewards stay stock until the data tables
  can name parts by key (as cars, `car_ids.md`).

### Saves

The stock file stays stock, always (the rule in `docs/modding.md`, "The
stock save stays stock"): a garage car's addon level is written as level 0,
the stock part (the live save keeps the real one), and no bit past the
stock map is ever set; `CheckStockSave` checks a stock file. The sidecar
(`launcher/car_saves.h`, version 2) adds:

| Holds | Key |
|---|---|
| Fitted addon parts per garage car: kind, part key, content hash | an addon car: inside its parked record as now; a stock car: its garage slot, car id and the stock file's hash |
| Owned addon parts per garage car | the same, a set of part keys |
| Unlocked addon parts (when a part isn't unlocked from the start) | car key + part key |

On load each fitted key becomes this PC's level while its garage slot still
holds the same car with the stock part of that kind fitted; otherwise, or
when the package is missing or has another version of a gameplay part, the
car keeps the stock part (level 0) and the entry is parked.

### Parked parts

Parking is a fault the player sees, never a quiet one and never a
deletion. Everything the read couldn't put back (a car whose package is
missing, a part whose package is missing or changed, a part whose slot
holds another car or another part of its kind) stays in the sidecar
exactly as it was and is written back with every save. Each is listed with
the car, its garage slot, the part and why:

- a notice at load and again on entering the garage (`hooks/car_sidecar.cpp`,
  `RemindParked`), for the cars and the cars' parts; the save's shared parts
  (owned addon wheels whose package is gone: on no car) aren't in the
  notice, only in the log and the Mods tab (John, 2026-12-12);
- the log (`parts: parked (kept in the sidecar save, not deleted): ...`);
- `parked_parts.xml` beside the mod list, written at each load, for the
  launcher's Mods tab, which lists them under **Missing Mods Referenced By
  Save File** (each entry with the sidecar save it's in). The notice has
  the same title.

The player fixes it (installs the package again, or frees the slot),
changes the car, or deletes it: the Mods tab's **Delete from Save** on an entry
(confirmed first) adds it to `forget_parked.xml` beside the mod list; at the
game's next load of that save the entry is dropped from the sidecar
(`car_saves::ForgetParked`: the parked car or part only, the stock save
untouched) and, once the sidecar is written without it, off the forget list
(**Undo** takes it off before then). Nothing else is dropped by SBX. A missing addon car shows as a
stand-in, the game's default car (id 0, the RX-7: the id `Car::Clear`
gives; a new game has no starting car), in its slot, playable, until the
package is back (`docs/car_ids.md`, "Sidecar save"). `TuningScreen::LoadOwnedParts`/`StoreOwnedParts` keep
the stock bits as they are and read and write the addon owned set
through the catalog; `CarValue` adds the owned addon parts' `Value`.

### Shop and menus

- `LevelCount`, `TypeCount` (`tuning_pages.cpp:581-610`): stock count,
  minus hidden stock parts, plus the car's addon parts of the kind.
- `GetPrice`, `GetCurrentChoice`, `GetChoiceFlag`, `IsItemAvailable`,
  `EquipChoice`, `LoadCurrentChoices`, `StoreToGarageCar`
  (`tuning_tables.cpp`): a choice past the stock ones goes to the
  catalog (price, owned, unlocked, its level); stock choices read the
  screen's arrays as now. The choice-to-level map handles the remaps the
  menu already has (the spoiler's sixth type, the bonnet's two choices,
  the differential's 3 x 3).
- Rows past ten (built, round 2; not play tested): an item's choices up to
  128 (`kMostChoices`; the cursors are bytes). Ten rows or fewer: the
  original pages. Past ten, the level pages of power items 1-3, power train
  items 0-3 and the body go through the original's scrolled level list (power
  item 0's: eight rows from `level - unknown_25100`, `MenuStepList`, the
  scroll bar 976/1013), and aero's type pages through the same list with
  their own window row (`type_list_row`, `previous_type_list_row`; aero's
  item list keeps `unknown_25100`). The rows' named animations go by the
  window's row (`ShownLevelRow`). A part's row shows its name string, else
  "TYPE n"; its help line on the level page is `part.<car>.<key>.help`, else
  none (the stock help is by level and would name another one).
- Pictures: a part's `Picture` is a texture entry of the tuning movie
  (stock logos); its own picture file is a later step.
- The per-car menu counts become data for stock parts too: a stock level
  with no model and no record (the 4 cut cars' missing variants) can be
  hidden by the stock catalog rather than drawing nothing.

### Online, replays, leaderboards

- **Online:** a new message after the car key (type 41, reliable): the
  side, then per fitted addon part its kind (1 byte), key (32 bytes) and
  hash (8). 41 bytes a part: 25 kinds fit one message under EOS's
  1,170-byte limit. Message 13 carries the fallback levels for addon
  parts (an older peer never sees a level past its tables); the receiver
  maps keys to its own levels once both arrive. A gameplay part missing
  or with another hash: can't ready up, the notice names the part; a
  cosmetic part missing: the fallback, silently. Protocol version 3.
- **Replays:** the key file (`rep....SBX`) gets the racers' fitted addon
  parts (racer, kind, key, hash); the replay file keeps the fallback
  levels. Loading: a gameplay part missing or changed refuses the replay
  (as a missing car does); a cosmetic one shows the fallback.
- **Fingerprint and ranking:** `<Stock>` edits change stock cars, so
  they count in the gameplay fingerprint (as a table patch would). Addon parts' own
  records don't (they change only cars that fit them), but a run whose
  car has a gameplay addon part fitted isn't ranked
  (`launcher::cars::RankedRun`), as an addon car isn't.

### The stock catalog

`sbx --dump-parts` (and the installer, beside the table dumps) writes the
stock catalog per car to `ASSETS/PARTS/<CAR>.xml` in the same format:
each stock part's kind, level, records, model places (only those with a
file) and the menu's counts. A reference for modders, generated from the
player's own data (not shipped), and the baseline `--validate-mods`
checks `<Stock>` edits against.

### Step 1: what is data

Step 1 was to move the parts' code tables into TABLES.xml. Checked against
the original's instructions (`generated/`) and with
`tools/derex/find_data_copies.py`: none of them is a table in the image.
Each is instructions, a jump table, a table built on the stack, or pooled
float constants other code shares, so they stay code (the same rule as
`docs/game_data.md`, "Native code reads the tables, not copies"):

| Data | Native code | The original |
|---|---|---|
| Effect tables (engine stages, idle rise, inertia, the other kinds, NA and turbo) | `vehicle_setup.cpp:606-632` | `Vehicle::ApplyTuning` (`sub_820C0B48`) loads 89 pooled float constants (0x82000A20-0x82002C9C) into registers and stores them into its frame tables; repeated values in a table are one constant (1.05 is levels 1 and 2 of both stage tables), and many constants are shared with other functions |
| Nitrous amounts and factors | `vehicle.cpp:1242` | `Vehicle::SetUp` (`sub_820C2F70`) builds both on its frame (immediates and pooled constants) |
| `kGroupRanges`, `kUnlockedRanges` (and the new game ranges) | `data_load.cpp:102, 112` | `Defaults::Init` (`sub_820CCB60`): a jump table on the group, then bit-by-bit `ori`/`oris` sets; the 15-word sets at 0x826B2D24... are zeroed `.data` it fills at start |
| `kPartFirstBit` | `career_progress.cpp:313` | `Rewards::Grant` (`sub_82114D88`): a switch on the kind (a byte jump table), each case an `addic` immediate |
| The shop's price shares | `tuning_tables.cpp:660` | `SetPrices` (`sub_821D9198`): pooled constants shared with `ApplyTuning` and others (the same numbers as `PartValueShares` rows, which it doesn't read) |
| `kPartShareRanges` | `garage_screen.cpp:674` | `CarValue` (`sub_8218FF88`): compares on immediates and pointers into `PartValueShares` (already a table, read by row) |
| `CategoryItemCount`, `LevelCount`, `TypeCount` | `tuning_screen.cpp:43`, `tuning_pages.cpp:581, 596` | `sub_821CABF8`, `sub_821CAC60`, `sub_821CACF0`: compare chains and a byte jump table returning `li` immediates |
| `kAeroPictureTables`, `kAeroPictureTableOfCar` | `tuning_commands.cpp:4083, 4176` | `AeroPartValue` (`sub_821DC718`): about 800 `stw` of immediates onto its 4,400-byte frame, and a switch on the car id |

So nothing moved and stock behavior is unchanged. What a package can edit
of the stock parts today is in `docs/modding.md`, "Editing stock parts".
Making the effect tables, prices, counts or bit groups editable needs data
SBX defines itself (not dumped from the disc), or the catalog (`<Effect>`,
`Price`, `<Stock>`): open question 12.

### Steps

| # | Step | Size (lines, rough) | Notes |
|---|---|---|---|
| 1 | Tables to data: the `ApplyTuning` effect tables, `kGroupRanges`, the price shares, `PartValueShares` ranges, the menu counts and `kAeroPictureTables` into TABLES.xml (effects `Gameplay="true"`), read through refs | 0 | Checked: none is image data (above); they stay code |
| 2 | `launcher/part_addons.*`: `PARTS.xml` parse and checks, kinds, keys, level and place assignment, hashes; `--validate-mods` and the Mods tab list parts | 1,200 + 400 tests | No engine change yet |
| 3 | `game/part_catalog.*` and the physics hooks: `GetCarParts` arena blocks, `CopySpec`, `GetTire`, `ApplyTuning`, nitrous, `<Stock>` edits | 500 | Difftest stock cars: same |
| 4 | Models: level -> place in `SetParts`, `SetInterior`, the stand's preview; `CarModelAsset` by place; generalize the cut cars' empty-slot fallback | 300 | Garage and race test per kind |
| 5 | Saves: sidecar version 2 (fitted, owned, unlocked addon parts), fallback levels in the stock file, `CarValue` | 500 + 300 tests | Load an SBX save in the original-format readers to check |
| 6 | Shop: counts, the per-choice getters and setters, the type rows' window, names, pictures by entry | 900 | Riskiest: the movie rows; ask before touching the XMD |
| 7 | Online message 41, replay key entries, `RankedRun` | 400 | Two PCs (LAN) |
| 8 | `--dump-parts`, docs (`docs/modding.md` "Adding parts", this page's status) | 300 | |
| 9 | Later: set a loading only the picked parts (variants past the slot runs, shorter garage loads); the wheel registry (generic `WHEELS.xml`: wheel numbers, table 73 rows, model ids, brands, save bits by key); interior variants; rival builds and rewards naming parts by key; part pictures as files | | Each its own milestone |

About 5,000 lines for steps 1-8, tests included.

### Decisions

The design's open questions, as decided (2026-12-12):

1. Addon levels start after each kind's full stock room.
2. A stock car's addon parts go back only while its slot holds the same car
   (with the stock part of that kind); otherwise they're parked, kept and
   shown ("Parked parts"), never dropped. A missing or changed part: the car
   runs with level 0.
3. Gameplay or cosmetic is declared on every part (`Gameplay`).
4. and 12. Stock part stats: both SBX-defined shared tables (the `Part*`
   engine tables) and per-car `<Stock>` edits, with effects as rows by
   field and data points on the curve.
5. A part's row is its `From` level's with fields changed.
6. The turbo stages 11-15 stay unreachable (forks may enable them).
7. M7 is names and rows in the game's own menus.
8. The wheels are their own milestone, right after M7.
9. Prices: a share or flat.
10. Addon parts are on sale from the start.
11. Body kits past two reuse the stock kits' doors and mirrors.
