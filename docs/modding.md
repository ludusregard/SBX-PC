# Making mods

How to make a mod package for SBX PC: the folder layout, the manifest, table
patches, new files and new text, the load order and conflicts, and how to
check a package. The plan for what comes later (new cars) is in
[modding-plan.md](modding-plan.md); the file formats are in
[game_data.md](game_data.md).

## What goes where

```
<game folder>/PATCH_DATA/           SBX's own fixes and redraws (shipped, always on: --patches)
<game folder>/ADDON_DATA/
  ADDON.xml                         the languages and font scripts (built in)
  LANGUAGE/ FONTS/ CUSTOM_MUSIC/    the built-in addons: no manifest
  <any other folder>/MOD.xml        a mod package
<game folder>/mods.xml              which packages load, in order (the launcher's Mods tab)
```

Every folder in `ADDON_DATA` other than `LANGUAGE`, `FONTS`, `CUSTOM_MUSIC`
and the folders `ADDON.xml` names is a package. A folder there without a
`MOD.xml` is listed as an error and not loaded. Folders starting with a dot
are skipped.

## A package

```
ADDON_DATA/Z33_Tires/
  MOD.xml
  BUILD/                  laid out like PATCH_DATA/BUILD
    BUILD.xml             its master TOC (optional): file ids by path, texture redraws
    00000072.bin          a file named by its archive id
    cars/z33/body.xpr     a file the TOC names
    TEXTURES/...          redraws the TOC names
  BUILD_CRS/              like PATCH_DATA/BUILD_CRS (master TOC BUILD_CRS.xml)
  TABLES/
    CarTires.xml          a table patch, one file per table
  CARS/MYCAR/body.bin     a new file the manifest names by key
  NEW/...                 new files by folder: each file's key is its path in it
  STRINGS/
    EN.xml                new text by key, one file per language
```

`MOD.xml`:

```xml
<Mod Id="z33_tires" Name="Z33 tires" Version="1.0" Author="someone">
  <Description>Wider tires for the Z33.</Description>
  <Requires Id="tire_pack"/>
  <After Id="other_mod"/>
  <Conflicts Id="z33_alt"/>
  <Build Path="BUILD"/>
  <BuildCrs Path="BUILD_CRS"/>
  <Tables Path="TABLES"/>
  <Asset Key="MYCAR.body" Path="CARS/MYCAR/body.bin"/>
  <Assets Path="NEW"/>
  <Strings Path="STRINGS"/>
  <Car Key="Z33_LIGHT" Base="Z33" Path="CARS/Z33_LIGHT/CAR.xml"/>
</Mod>
```

- `Id` (required): 1-64 letters, digits, `_`, `-` or `.`; unique among the
  packages. The mod list, `Requires`, `After` and `Conflicts` use it. `Name`
  defaults to the Id; `Version`, `Author` and `Description` (an attribute or
  an element) are shown in the launcher.
- `Requires`: that package must be installed, enabled and loading; it loads
  before this one, so this one can change what it gives.
- `After`: when that package is enabled, it loads before this one.
- `Conflicts`: while that package loads, this one doesn't (the launcher
  says so; disable one of them).
- `Build`, `BuildCrs`, `Tables`, `Assets`, `Strings`: the package's folders,
  each optional. No folder is searched for: content in a folder the manifest
  doesn't name is ignored. Paths are relative to the package and matched
  without case.
- `Asset`: a new file by key ("New files" below); as many as the package has.
- `Car`: an addon car (below, "Adding a car"), any number.

The archive folders work exactly like `PATCH_DATA`'s
([game_data.md](game_data.md), "Patch data"): files named by id or listed in
the master TOC and the TOCs it names, uncompressed, any size. The same TOCs
name texture redraws (`<ByHash>`, `<ById>`; "Texture library"). A package
can replace any existing archive id and texture, and add textures to a
texture pack; new files get new ids by key ("New files" below).
Archive paths must be ASCII (the game's paths are C strings).

The language and font ids (every id in a `LANGUAGE` or font folder) are
served by the languages only: a package's file for one is ignored and
logged, as `PATCH_DATA`'s is.

## Table patches

The tables in the executable (car tables, physics and course tables, menus;
[game_data.md](game_data.md), "Tables in the executable") are changed with
patches, never whole dumps: a patch lists only what it changes, so two
packages that change different fields of a table both apply, and a patch
keeps working when SBX names more of the table. The format is the one in
`src/launcher/table_dump.h`, "Patches" (also [game_data.md](game_data.md),
"Tables in the executable"). The easy way to make one: copy the dumped files
you want to change from `ASSETS/TABLES/SBX` to a folder, edit them, and run
`sbx --diff-tables <that folder> --out <package>/TABLES`: it writes a patch
for each table that changed, with only the changed values
(`tools/derex/table_files.py diff` does the same).

`TABLES/CarTires.xml`:

```xml
<Table Name="CarTires" Mode="patch">
  <Row Index="7" front_width="245" rear_width="265" />
</Table>
```

- Rows tables: `<Row Index="n" field="value" .../>`, only the fields that
  change. A table with a `Key` in TABLES.xml (`Achievements`,
  `ProfileSettingIds`: their `id`) can name the row by the key field's stock
  value instead: `<Row Key="25" kind="1"/>`. The car tables go by row index
  (a car number or model block, as the table's `Doc` in TABLES.xml says;
  `docs/tables/` lists each table's rows with KEYS.xml's labels, and the
  dumps and patches write a row's label as a comment, `<!-- 7 Z33 -->`).
- Constants tables: `<Constant Name="gravity" Value="9.8"/>`.
- Strings tables: `<String Index="3" Value="..."/>`; the stock string count
  as the index adds one at the end, as long as the strings still fit.
- Raw tables: `<Bytes Offset="64">00FF</Bytes>`.
- Values are written as in a dumped file (decimal, `0x` hex, floats, text,
  table references for pointers). A row index must be one the table has,
  except in a growable table (below).

A patch that names a table TABLES.xml doesn't have, a row, field or constant
the table doesn't have, a value that doesn't read, a key no stock row has,
strings that don't fit, or a row added out of order or to a table that isn't
growable (below), is an error, and a whole dump (a `<Table>`
without `Mode="patch"`) is refused: the package doesn't load at all (the
launcher and the log say why). The patches are checked against the
player's dumped tables (`ASSETS/TABLES/SBX`), so install the game first.

The engine merges the patches over the player's dumped tables in load order
before the game's image is made, with either `sbx_image_source` (`image`:
the merged tables written over the image map; `tables`: the merged files
are the tables). A table with no dumped file (an install from before the
table was in the schema) takes the image's values as its base.

### Adding rows

The per-car and per-block tables a new car needs rows in are growable
(`Grow="extend"` in TABLES.xml; the list is in [game_data.md](game_data.md),
"Tables in the executable"): a patch can add rows past the stock ones. The
stock rows stay as they are; the added rows go to an extension block SBX
keeps outside the image, and the game's code reads them by index after the
stock rows (TachFaces row 72 is the first added one).

```xml
<Table Name="TachFaces" Mode="patch">
  <Row Index="72" Add="true" From="7" curve="1" />   <!-- the next row: a copy of row 7, one field changed -->
  <Row Add="true" faces="4 5 6" />                   <!-- appended after it: a copy of row 0 -->
</Table>
```

- Rows are added in order: `Index` must be the table's next row (its rows so
  far, the stock ones and those packages before added); without `Index`,
  `Add="true"` appends. `Add` with a stock row's index is an error, and so is
  adding to a table that isn't growable.
- An added row starts as a copy of its `From` row (stock or added before it;
  default the table's fallback row, row 0 unless TABLES.xml says), the bytes
  between fields too, and the patch sets the fields it gives. A row with no
  fields is a plain copy.
- An added row is changed later like any other row (`Index`).
- `CarTires` and `CarWheels` have the traffic cars' rows after the model
  blocks' (rows 45-60): their added rows continue the blocks (the first added
  row, `Index="61"`, is block 45's).
- A growable strings table (`CarModelNames`) appends strings past its stock
  ones (`<String Index="45" .../>`) whatever their length; a pointer can name
  one (`<Row Add="true" name="CarModelNames[45]"/>` in `CarModelNameList`).
- Two packages appending rows each get their own (no conflict); two giving
  the same row index edit the same row (the later wins, listed as a
  conflict).
- An index past a table's rows (no added row there) reads its fallback row,
  logged once per place in the code ("tables: TachFaces has no row 80 ...").
  `BodyKits`, `AeroSets` and `CarOpenings` read on past their stock rows as
  the original does, for the stock cars they have no rows for.

A row added by hand is reached only by an index the game already uses past
the table (a car whose block has no `CarOpenings` row, say). Addon cars
(below) get their rows from the car registry, after every package's.

### SBX's own tables

Some of what a package can patch was never data in the executable: numbers
the original builds on its stack or tests in code. SBX defines those as
tables of its own (`Source="engine"` in TABLES.xml, no address; their stock
values are in SBX's code, the same for every disc). They're dumped to
`ASSETS/TABLES/SBX` and patched exactly like the others, rows added too;
one not dumped yet (an install from before it existed) patches over its
stock rows. Now: the course tables, `CourseRoutes`, `CourseRouteRules`,
`StartPositions`, `CoursePlaces`, `CourseScenery`, `SceneryAreas`,
`TrackZoneRanges`, `TvZoneForks`, `FreeRunCameraZones` and
`ParkingAreaEntries` ([courses.md](courses.md), "The course tables"); the
parts' effect tables `PartEngine` to `PartWeight` ([parts.md](parts.md)); and
the tuning's designer numbers: `TuningConstants` (one row: an aftermarket
wheel's mass off its axle, the mass and the tire width per inch-up, the track
per wheel offset and per body kit word, the mass off with the rear spoiler
taken off and with set-up word +152, the torque curve raise's cap),
`CarInchUps` (by car id) and `WheelBrands` (the wheel shop's 17 brands)
([wheels.md](wheels.md)). A package can edit the stock races (a full
rebalance) as well as add new ones. A new race on the stock map is a row added
to both `CourseRoutes` and `CourseRouteRules` at the same index:

```xml
<!-- TABLES/CourseRoutes.xml: course 23, a copy of course 11 with its own finish -->
<Table Name="CourseRoutes" Mode="patch">
  <Row Index="23" Add="true" From="11" places="294 10 248 0 -1 -1 -1 -1 -1 -1" />
</Table>
<!-- TABLES/CourseRouteRules.xml: on the race map, walked by its section list -->
<Table Name="CourseRouteRules" Mode="patch">
  <Row Index="23" Add="true" From="11" />
</Table>
```

The new race is a row of the time attack's course list, after the 8 stock
ones; its name is the string `course.<number>.name` (`course.23.name` here,
in the package's `STRINGS/`). The course tables that change races
(`CourseRoutes`, `CourseRouteRules`, `StartPositions`, `CoursePlaces`,
`CourseScenery`, `ParkingAreaEntries`) are gameplay tables: a package that
changes them is unranked. An edited stock race's records are kept beside the
saves (`course_records.bin`), never in the save.

## Adding a car

A package can add cars. Each has a key (its name everywhere: saves, replays,
online), a base stock car and a `CAR.xml`:

```xml
<Mod Id="sample_cars" Name="Sample addon cars" Version="1.0">
  <Car Key="Z33_LIGHT" Base="Z33" Path="CARS/Z33_LIGHT/CAR.xml"/>
</Mod>
```

```xml
<Car Unlocked="true">                         at the dealer from a new game (default true)
  <Spec>                                      the base car's spec, these fields changed
    <Field Name="mass" Value="1150"/>
    <Field Name="stages[0].max_rpm" Value="8200"/>
    <Bytes Offset="640">00000001</Bytes>      raw big-endian bytes at a spec offset
  </Spec>
  <Aero Car="Z33"/>                           another road car's aero part records (default the base's)
  <Picture Frame="7"/>                        the car lists' picture, 0-44 or -1 (default the base's)
  <Names Name="my.name.key"/>                 its text's string keys (below; default car.<KEY>.name...)
  <Row Table="TachFaces" From="0"/>           its row in a growable table (below)
  <Row Table="AreaLayouts" Index="3" .../>
</Car>
```

- `Key`: 1-32 letters, digits, `_`, `-` or `.`; not a stock car's label. Two
  loading packages with one key: the later in the mod list doesn't load.
- `Base`: a stock car's label from `data/KEYS.xml` (`Z33`, `ECLI`...) or
  its number; not a traffic car.
- `Spec` fields are named as in `src/game/car_spec.h`: block 1 (`mass`,
  `wheelbase`, `gear_ratios[0]` to `[8]`, `final_drive`, the suspension and
  brakes...), block 2 (`displacement`, `engine_type`, `turbo`, `model_year`,
  `value`, `maker`, `list`, `ride_height_steps[n]`), the engine stages
  (`stages[0-15].max_rpm`, `.torque_curve[0-31]`, `.max_boost`...), the
  tires (`front_tires[0-20].grip_forward`, `rear_tires[...]...`), the paints
  (`paints[0-12].hue`...) and `stock_wheel.model`. The full list is
  `launcher::cars::SpecFieldNames` (`src/launcher/car_addons.cpp`). A name or
  value that doesn't read is an error.
- `Row`: the car has a row in each growable table a car or model block has
  rows in (`TachFaces`, `SplitTachFaces`, `AltTachFaces`, `PageLayouts` x 2,
  `AreaLayouts` x 8, `InteriorMarks`; by block: `CarTires`, `CarWheels`,
  `PaintRecords`, `CockpitPoints`, `BodyKits` x 2, `AeroSets` x 2,
  `PaintVectors`, `CarModelNameList`, `GarageCameraPresets`, `CarOpenings`,
  `EngineSoundRecords`). Each is a copy of its base car's (or base block's)
  row, or the table's fallback row where the base has none (a BOSS car's
  `InteriorMarks`, a cut car's `BodyKits`); a `<Row>` copies `From` a stock
  row instead and sets the fields it gives (`Index`: which of the car's
  rows, in a table with several).

**Its text.** The four texts a car shows (the maker line, the name, the
class and the help line) are new strings ("New text" below) by key: the
keys `<Names Maker="..." Name="..." Class="..." Help="..."/>` in CAR.xml
gives, else `car.<KEY>.maker`, `car.<KEY>.name`, `car.<KEY>.class` and
`car.<KEY>.help`. A text the package doesn't give is the base car's.

```xml
<Strings>                                    STRINGS/EN.xml, with <Strings Path="STRINGS"/> in MOD.xml
  <String Key="car.Z33_LIGHT.maker">NISSAN</String>
  <String Key="car.Z33_LIGHT.name">FAIRLADY Z LIGHT</String>
</Strings>
```

**Its model files.** The game loads a car's models from three runs of
archive ids per model block (set a, the garage and menus: 890 + 226 x
block; set b, the race: 11060 + 197 x block; set c, the cockpit: 19925 +
55 x block; `docs/game_data.md`, "Car models: sets a, b and c"). An addon
car's file at place `n` of a run is its package's new file
`CARS/<KEY>/A/<n>` (`B`, `C`) ("New files" below), else its base block's:
the body is place 0, the node file 2, set a's part slots 3 on. So a car's
own body for the race is `CARS/<KEY>/B/0` and its node file
`CARS/<KEY>/B/2`; with `<Assets Path="MODELS"/>` they are the files
`MODELS/CARS/<KEY>/B/0` and `.../B/2`. Give a set's files together (a body
with its base's node file won't fit). Its wheels, engine sounds, team
emblem and the car lists' picture go by the base block.

What works now: a car with its own spec, aero records, table rows, text
and (untested) model files, else its base car's. It's listed at the dealer,
the car list and the online pick after the stock cars, races, saves and
replays. Not yet: its own picture in the car lists (a stock frame), part
catalog, sounds and wheels, and naming it in the career's data tables
(rival builds, rewards).

How the game sees it: the registry (`src/game/car_registry.h`) gives each
car an id from 1024 by its key (`docs/car_ids.md`); its model block is its
id, and the per-block tables read its rows. Its spec is made at boot from
the base car's (log: `cars: Z33_LIGHT from sample_cars: id ...`). Lists hold
128 cars (the dealer's two lists, the car list) and 64 (the online pick):
addon cars past that aren't listed (logged once).

Saves: the stock save file stays a stock save (the original game and the
other disc read it); addon garage cars, their unlocks and results go to
`TXR_DATA_1.SBX` beside it. A car whose package is removed is kept there
and comes back when the package does. Replays with an addon car have a key
file beside them; one whose car isn't installed (or is another version:
the CAR.xml changed) doesn't load. Online: both players need the same
package (`docs/online.md`, "Addon cars"). Addon cars are never ranked.

`tests/addon_cars/sample_cars` is a package with two cars to try.

## The stock save stays stock

A rule for everything SBX and packages add: the game data file
(`TXR_DATA_1`) stays a save the original game reads on the console or
Xenia at all times. Only stock car ids, stock part levels and the stock
layout go in it; addon cars, addon parts, added rows and anything parked
live only in the sidecar file beside it (`TXR_DATA_1.SBX`). An addon part
is written as level 0 (the stock part), an addon car as the game's default
car (id 0, the RX-7) in its slot. The launcher tests write a save with
addon cars and parts and check that the stock file holds nothing out of the
stock range (`launcher::car_saves::CheckStockSave`). See
[car_ids.md](car_ids.md), "Sidecar save", and [parts.md](parts.md),
"Saves".

## Adding parts

A package adds parts to a car (a stock car's label or an addon car's key)
and changes that car's stock parts with a parts file per car, named in
`MOD.xml`:

```xml
<Mod Id="z33_brakes" Name="Z33 brakes" Version="1.0">
  <Parts Car="Z33" Path="CARS/Z33/PARTS.xml"/>
  <Tables Path="TABLES"/>
  <Strings Path="STRINGS"/>
</Mod>
```

`PARTS.xml`:

```xml
<Parts>
  <Part Key="RS_BRAKES" Kind="brakes" Gameplay="true" From="6" Price="0.5">
    <Effect strength="1.8" heat="+20"/>
  </Part>
  <Part Key="STAGE_X" Kind="engine" Gameplay="true" From="9" Price="flat:90000">
    <Effect stage_factor="1.5"/>
    <Stage rev_limit="8400" torque="x1.08"/>
    <Point Rpm="5600" Power="+30"/>
  </Part>
  <Part Key="VOLTEX_FB" Kind="front_bumper" Gameplay="true" From="2">
    <Aero front_lift="-0.2" drag="x0.98"/>
    <Model Set="A" Path="MODELS/fb_a.bin"/>
    <Model Set="B" Path="MODELS/fb_b.bin"/>
  </Part>
  <Part Key="CARBON_LIP" Kind="front_bumper" Gameplay="false">
    <Model Set="A" Path="MODELS/lip_a.bin"/>
  </Part>
  <Part Key="WIDE_KIT" Kind="body_kit" Gameplay="true" From="1" Doors="1">
    <Aero front_weight="+3"/>
  </Part>
  <Stock Kind="brakes" Level="3"><Effect strength="1.3"/></Stock>
  <Stock Kind="front_bumper" Level="4" Hidden="true"/>
</Parts>
```

- `Key`: 1-32 letters, digits, `_`, `-`, `.`; unique within the car.
- `Kind`: engine, intake, exhaust, nitrous, transmission, drivetrain,
  suspension, brakes, weight, front_bumper, side_skirts, rear_bumper,
  rear_spoiler, bonnet, mirrors, headlights, tail_lights, fenders,
  body_kit.
- `Gameplay="true"` or `"false"`, required. A gameplay part changes how the
  car drives: it's in the part's content hash, a peer without it can't
  race with it, and a run with it fitted isn't ranked. A cosmetic part has
  no `<Effect>`, `<Aero>`, `<Stage>` or `<Point>`; it plays as its `From`.
- `From`: the stock level its rows start from (default 0; a body kit's is
  stock kit 1 or 2, whose models, doors and mirrors it uses, `Doors` 0-2
  for another door place).
- Rows, each `From`'s with fields changed (`1.8` sets, `+0.1` or `-0.1`
  adds, `x1.05` multiplies): `<Effect>` for the performance parts (fields
  in [parts.md](parts.md), "The effect rows"), `<Aero>` for the aero parts
  (front_weight, rear_weight, front_lift, rear_lift, drag, side_drag, flags,
  word_28, word_32), `<Stage>` for an engine part (max_rpm, rev_limit,
  torque, engine_inertia, torque_factor, engine_braking, engine_inertia_2,
  turbo, boost_gain, max_boost, boost_torque_loss, blow_off).
- `<Point Rpm Power|Torque [Width]>`: a data point on the engine's torque
  curve, any kind of part: `Power="+30"` adds 30 PS at that rpm (`Torque`
  in kgf m), spread over `Width` rpm on each side (default 800).
- `Price`: a share of the car's value (`0.5`) or a flat amount
  (`flat:90000`); default the `From` level's. `Value`: added to the car's
  value, a share. Addon parts are on sale from the start.
- `<Model Set="A|B">`: its garage and race models; the part takes a free
  place in its kind's run on the car's model block. Without one it shows
  its `From`'s model. Mirrors, the engine and the body kits have no places
  of their own yet.
- Names: new text `part.<car>.<key>.name` (else the row's number).
- `<Stock>`: this car's stock part changed (rows as above) or `Hidden`.

The effects every car's stock levels use are SBX's own tables (engine
tables, "SBX's own tables"): `PartEngine`, `PartIntake`, `PartExhaust`,
`PartNitrous`, `PartTransmission`, `PartDrivetrain`, `PartSuspension`,
`PartBrakes`, `PartWeight`. Their rows are level x 2 + engine (0 NA, 1
turbo); their fields are the kind's (as `<Effect>`), then a data point
(`point_rpm`, `point_power` in PS, `point_width`; 0 none). A package
patches them like any table, in its `TABLES` folder:

```xml
<Table Name="PartBrakes" Mode="patch">
  <Row Index="6" strength="1.3"/>  <!-- level 3, NA -->
  <Row Index="7" strength="1.3"/>  <!-- level 3, turbo -->
</Table>
<Table Name="PartIntake" Mode="patch">
  <Row Index="13" point_rpm="5600" point_power="30"/>  <!-- level 6, turbo: +30 PS at 5,600 rpm -->
</Table>
```

Stock part changes (these tables and `<Stock>` rows) change stock cars, so
they're in the gameplay fingerprint: no run is ranked with them. Addon
parts change only the cars that fit them.

In the shop an item's addon parts are rows after its stock ones, up to 128
choices an item: past ten rows a level or aero type list scrolls eight rows
at a time, as the engine's does. Not yet in the shop: the bonnet, the
differential and the tires. A part's help line on its row is the text
`part.<car>.<key>.help`, if the package has it.

A package that's missing or changed doesn't lose anything: the car keeps the
stock part (level 0) and the part waits in the sidecar save, with a notice
naming the car, its garage slot and the part ([parts.md](parts.md), "Parked
parts"). The launcher's Mods tab lists every parked entry under **Missing
Mods Referenced By Save File**; **Delete from Save** on one (confirmed
first, **Undo** until then) drops it from the save's addon file at the
game's next load of that save (the save itself is never changed).

## Adding wheels

Wheels are every car's. A package names a wheels file, `<Wheels
Path="WHEELS.xml"/>` in `MOD.xml`, with a `<Wheel Key Brand From Gameplay
[Price]>` per wheel and its three files (`<Model Set="T|A|B" Path>`: the
texture, the garage model, the race model). Its record (and so its
physics) is its `From` stock wheel's; it gets a number past the stock 178
and a model of its own. In the stock save it's the stock wheel; the sidecar
keeps its key. The shop lists it in its `Brand`'s list (1-16; 0 is the
car's own wheel; or an addon brand's key) after the brand's stock wheels,
up to 512 wheels a brand; its price is `Price` (flat or a share of the
car's value), else its `From` wheel's brand's (50 for every stock brand);
it's on sale from the start. A package adds a brand with `<Brand
Key="MYBRAND" Logo="3"/>` in its WHEELS.xml: the brand list shows it after
the stock 17 once a loading wheel names it; its name is the text
`wheel_brand.<key>.name`, else its `Logo` brand's, and its logo that
brand's (none without `Logo`). Its name is
the text `wheel.<key>.name` if the package has it (`STRINGS/`), else its
`From` wheel's name; its picture is its `From` wheel's. Owned addon wheels
are the save's, as the stock ones are: the sidecar keeps them; one whose
package is gone is parked and listed in the Mods tab ([wheels.md](wheels.md)).

The inch-ups the shop offers a car are `CarInchUps` (by car id; an addon
car's row is its base car's unless its CAR.xml gives `<Row
Table="CarInchUps" max_inch_up="4"/>`), and the wheels' physics numbers
`TuningConstants` ("SBX's own tables").

## Editing stock parts

What a package can change of the stock tuning parts (how parts work:
[parts.md](parts.md)):

- Aero parts (bumpers, skirts, spoilers, bonnets, mirrors, lights,
  fenders, body kits): their weights, drag and lift are per-car records in
  BUILD 74-82, replaced as whole archive files (gameplay ids).
- Engine stages and tires: records in the car's spec (BUILD 72), the whole
  file; an addon car changes its own by field (`<Spec>`, "Adding a car").
- Body kits' and aero sets' part levels: the `BodyKits` and `AeroSets`
  tables, by field.
- A part's value in the car's value and resale: `PartValueShares`, by row
  (the shop's prices don't read it).

- The other performance parts' effects (engine stages' factors, intake,
  exhaust, nitrous, transmission, drivetrain, suspension, brakes, weight):
  SBX's own effect tables (`PartEngine` to `PartWeight`), by field, for
  every car, or `<Stock>` in a car's `PARTS.xml` for one car, and data
  points on the torque curve ("Adding parts").

Not yet: the differential's effects, the shop's stock prices, the menu's
counts and the owned-bit groups (code, not tables; [parts.md](parts.md),
"Step 1: what is data").

## New files

A package adds files the game doesn't have by naming them with a key; the
loader gives each an archive id past the game's (BUILD is 0-23008,
BUILD_CRS 23009-24367, new files 24368 and up), and the game loads it
through `Archive::Load` like any other id. Two ways to name them, in one
package or together:

```xml
<Asset Key="MYCAR.body" Path="CARS/MYCAR/body.bin"/>
<Asset Key="MYCAR.spec" Path="CARS/MYCAR/spec.bin" Gameplay="true"/>
<Assets Path="NEW"/>
```

- `<Asset Key Path>`: one file. `Gameplay="true"` puts it in the gameplay
  fingerprint (below).
- `<Assets Path>`: every file in that folder and its sub-folders, its key
  the path in the folder with `/` (`NEW/MYCAR/wheel.bin` is
  `MYCAR/wheel.bin`). Files under `GAMEPLAY/` in it (`GAMEPLAY/...` keys)
  are gameplay files. Names starting with a dot are skipped; a file whose
  path isn't a key is skipped (noted), and so is one whose key an `<Asset>`
  gives.
- A key is 1-128 letters, digits, `_`, `-`, `.` and `/` (not first or last),
  matched with case. Paths must be ASCII, as the game's are.
- The files are loose and uncompressed, any size; like a replaced id
  they're read whole, so one the game loads into the shared load buffer
  must fit in it.
- **Ids:** the keys of every loading package, each placed by the first
  package (in load order) that gives it, sorted by that package's `Id` and
  then the key, get 24368, 24369... So the same set of packages gives the
  same ids on every PC; adding or removing a package can move them.
  Nothing should keep an id: saves, replays and online carry the key.
- A key two packages give is a conflict: the later one's file is served
  (at the first one's place), listed as for table fields ("conflict: new
  file MYCAR.body: one and two (two wins)").
- In the engine, `new_content::Assets().IdOf("MYCAR.body")`
  (`src/hooks/new_content.h`) gives the id; `game::ArchiveEntry(id)`,
  `ArchiveAssetSize` and `ArchiveLoad` take it as they take a stock id. An
  id past the new files has no entry: its size is 0 and a load of it is
  empty (logged).

The stock game asks for these ids only through the car registry: an addon
car's model files by key ("Adding a car"). Any other new file is reached
only by code that looks its key up.

## New text

New strings by key, one file per language in the `<Strings>` folder,
named by the language's code (`EN.xml`, `JP.xml`; the `Code` of
`ADDON.xml`'s languages, matched without case):

```xml
<Strings>
  <String Key="car.MYCAR.name">My Car</String>
  <String Key="car.MYCAR.help">A line&#10;and the next, &#xFFD6;in color&#xFFFC;</String>
</Strings>
```

- The text is UTF-8; XML escapes and character references (`&#xFFD6;`) are
  undone, so the game's control codes ([game_data.md](game_data.md),
  "String tables") can be written as references. A line end is a new line.
- Each key gets a string id past the stock strings (which end at 7,914):
  8192 and up, placed as the new files' keys are (the first package giving
  it, by its `Id`, then the key), whatever languages give it. 57,344 fit;
  a key past them gets no id (listed).
- `Strings::Get` serves the id in the game's language (`--language`; JP
  without languages), else the `EN` text, else the key itself, so a missing
  translation shows the English and a missing string its key. The language
  is read at start, as the rest of the language's files.
- A key two packages give in the same language with different text is a
  conflict; the later one's text wins.
- In the engine, `new_content::Strings().IdOf("car.MYCAR.name")` gives the
  id, for the formatting calls (`Strings::Format`) and the text a screen
  draws. The stock string ids and their lookups don't change.

## Load order and conflicts

The disc, then `PATCH_DATA`, then the enabled packages in the mod list's
order. For an archive id, a texture redraw, a table field, a new file's key
or a new string's key and language, the last one loaded wins. A package moves after the packages it `Requires` or loads
`After`, whatever the list says (a cycle doesn't load).

Two packages giving the same archive id, the same redraw, the same table
field, the same new file's key or the same new string (with different
values) is a conflict. It's allowed: the later one
wins, and the launcher's Mods tab, `--validate-mods` and the engine's log
list it ("conflict: archive id 72: tire_pack and z33_tires (z33_tires
wins)"). A package taking over one of `PATCH_DATA`'s ids is logged, not a
conflict.

## The mod list and the launcher

`mods.xml` beside the PC's settings (`SBX/sbx.toml`) lists every package in
order, enabled or not; with no file none is enabled:

```xml
<Mods>
  <Mod Id="tire_pack"/>
  <Mod Id="z33_tires"/>
  <Mod Id="z33_alt" Enabled="false"/>
</Mods>
```

The launcher's **Mods** tab lists the packages found in `ADDON_DATA` (name,
version, author, state), with a checkbox each, Up and Down to change the
order, and the selected one's description, errors and notes (conflicts, a
changed place in the order). It writes `mods.xml` at once; changes apply at
the next start. The launcher passes the file to the engine
(`--mod-list=<file>`); without it the engine reads `mods.xml` beside its
settings file.

Settings (Game > Patches, PC, restart): `patches` (on) loads `PATCH_DATA`
and the languages and fonts; `mods` (on) loads the packages the mod list
enables. `enable_mods_patches`, the one switch before them, is ignored with
a warning.

## Checking a package

```
sbx --validate-mods [--game <folder>] [--mod-list <file>] [--all]
```

Runs the engine's checks on the game folder's packages with its mod list
(or `--mod-list`; `--all`: every package enabled, in the list's order, then
the rest) and prints what would load, in what order, each package's errors
and notes, the conflicts, and each package's new files and strings with
the ids they get ("one: new file MYCAR.body: id 24370, CARS/MYCAR/body.bin
(1234 bytes)", "one: text car.MYCAR.name: id 8194 (EN, JP)"); the Mods tab
shows the same for the selected package. It also warns about files that
shouldn't be shipped: a file that is one of the disc's (by SHA-1 against the disc file
lists) or the same as a file the install has (by its hash in
`install.xml`, the dumped tables included), a table file that is a whole
dump or a patch that sets every value of its table, and an archive file for
a language id. It exits 1 when a package has an error.

The checks stay basic (John, 2026-12-12): what's plainly broken (a manifest
or package XML that doesn't read, a file it names that isn't in the
package, a wheel naming a brand no package declares, an addon brand's logo
file missing) is an error, and a package with an error is off: "disabled
(broken): <name>" with the reasons in `--validate-mods` and the engine's
log, "Disabled: <reason>" in the Mods tab. Nothing deeper is checked; the
warnings above don't turn a package off.

## The gameplay fingerprint

At start the engine logs a hash of what decides how a race plays ("packages:
gameplay fingerprint ..."): the merged bytes of the tables TABLES.xml marks
`Gameplay="true"`, their added rows included (the car tires and wheels, body
kits and aero sets, the grip, tire and axle tables, the collision box, physics and race constants,
the course tables, the AI's route masks, the race events' tables), the
files served for the gameplay archive ids (BUILD 72-96, the parameter and
data tables, and every BUILD_CRS id, the courses) from `PATCH_DATA` or a
package, and the new files marked gameplay (`Gameplay="true"`, or under
`GAMEPLAY/` in an `<Assets>` folder), by key and content. A new file's type
isn't known from its bytes, so the package says which ones decide how a car
drives or a race runs: a car's spec and physics data, a course's collision
or route; its models, textures and sounds are left out. A served gameplay
file is left out when it's what the baseline expects: its hash is in the
shipped `STOCK_HASHES.tsv` (beside `TABLES.xml`: the disc's hash of each
gameplay file and SBX's fix where `PATCH_DATA` has one, hashes only), or
it's an unchanged file of the launcher's unpacked `DATA` (its `LOOSE.tsv`),
so an unpacked install and a packed one hash the same
([loose_layout.md](loose_layout.md)). Without `STOCK_HASHES.tsv`,
`PATCH_DATA`'s files are counted and are the baseline (as before). The
leaderboards rank a time only while the fingerprint equals the baseline
(`docs/online.md`, "Leaderboards and time records"): patches on, and no
package changing a gameplay table (its value, not just its patch: the
installed table files are the baseline's tables) or serving a gameplay
file the baseline doesn't expect, and no edited gameplay file in `DATA` or
`PATCH_DATA`. An addon car's own rows aren't counted (they change only that car).
Mark a new table `Gameplay="true"` in TABLES.xml when it changes how a car
drives or a race runs.
