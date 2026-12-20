# Courses (`BUILD_CRS`)

How a course is put together: the course table and its files, the races
that run on a map, the route and the AI's data, the parts that are code
rather than data, and the plan for adding courses (milestone 11, the
course registry). The archive layout and how a course loads are in
`game_data.md` ("Courses"); this file goes inside the files and the code.

How much is known, per item:

- **Checked**: read in this game's code (the native code in
  `sbx_pc/src/game`, the asm comments in `sbx_pc/generated/`) and checked
  against this copy's files (`DATA/BUILD/TXR/BUILD_CRS_OUT`, the GUT
  Archive Tools dump; file `NNNNNNNN` is id 23009 + N).
- **Matched**: from notes on the same functions in the matched code
  (ITC-Recomp's own `docs/functions/track-route.md`, `ai-drivers.md`,
  `collision-world.md` and `docs/known-data.md`, in that repo), mapped
  with `itc_to_sbx_functions.tsv` and checked against this game's files
  where a file shows it.
- Anything else says "probably" or "not known".

File references are `sbx_pc/src/game/<file>:<line>` unless another folder
is named. All file examples are the race map's Night ids (variant 0,
23011-23383).

## Terms

The game uses several numbers that all get called "course". They are
different things:

| Term | Where | Values | What it is |
|---|---|---|---|
| **Place** | The course table's index / 3 | 0-7 | A map: 0 the race map (the expressway), 1 the test course, 2-7 the parking area scenes behind the front end. |
| **Variant** | Race data +32 (`course_variant`), the save's `mode` | 0-2 | The time of day: 0 Night, 1 Midnight, 2 Dawn. In the career it's also the save's mode. |
| **Course index** | `Courses` table row | 0-23 | place x 3 + variant: which files load (`CourseIndex`, `track_collision.cpp:2108`). |
| **Course number** | Race data +4 (`course`) | 0-22 | A race on a map: a row of the course routes table (start, laps, finish, path). 8-10 run on place 1, the rest on place 0. |
| **Route number** | Race data +8 | 0-48 | The race's start position (`Race::StartPosition`). 48 passed to `Race::SetRoute` means "the course's own", course + 20. |
| **Layout** | `Race::CourseLayout` | -1, 0-23 | Which course-specific models, signs and walls are on (below). |
| **Route bits** | Race data +24 | 12 bits | Closures: route slices narrowed, walls and models on. Set by the weekday. |
| **Course flags** | Race data +20 | bits 2-5 | The career's unlocked locations (the save's +104728); they open parts of the map. |
| **Zone** | `TrackZones` | 0-69 | Route stretches for the HUD's expressway signs (0-31) and place names (32-69). |
| **Branch** | Route section +3 | 1-29 | A road's number in the branch masks; some numbers mean something to the code (below). |

`game_data.md` calls race data +4 "the race mode" in two places ("place 1
for race modes 8, 9 and 10"); it is the course number. The race mode is
race data +827892.

## How a course is defined today

### The course table and its files (checked)

The `Courses` table (`0x825F2E40`, 24 rows of 8 bytes; `docs/tables/`,
`Courses`, `CoursePlace<N>Header`, `CoursePlace<N>Record(s)`) points each
course index at a header (two pool asset ids) and a record:

```
+0   collision mesh id        +4   route id
+8   set file 2 id            +12  set file 1 id
+16  area count n
+20  n x 12 bytes: the area's light file id, its first and last model id
```

Place 0's record is 80 bytes (5 areas); the others are 32 (1 area). The
ids are all `BUILD_CRS` (23009-24367). Three places read the table:

- `RaceScene::LoadScenery` (`race_scene.cpp:253-280`): header and record
  for the scenery.
- `TrackCollision::Load` (`track_collision.cpp:2062-2084`): the mesh and
  route ids.
- `LocationScreen::LoadScenery` (`location_screen.cpp:3023-3044`): the
  parking area scenes, index (row + 2) x 3 + the save's mode.

Races pick place 1 when the course number is 8, 9 or 10, else place 0 with
the race's variant (`race_scene.cpp:256`, `track_collision.cpp:2077`).

The files of one course (place 0, Night):

| Id | File | Shared between the three times? |
|---|---|---|
| 23009, 23010 | Header: pool 0's and pool 1's asset (not loaded in races, but pool 0's size is read) | No |
| 23011 | Collision mesh | Byte-identical |
| 23012 | Route (sections, slices, corners, route-bit lists) | Byte-identical |
| 23013 | Set file 2: entry 0 the 5 areas, 1 the light groups' textures and animations, 2 the light groups | Entry 0 identical; 1, 2 differ |
| 23014 + ... | Per area: a light file, then its models (a continuous id range) | Same layout, contents differ |
| 23383 | Set file 1: 0 the course XPR2, 1 the sky, 2 the set's always-drawn models, 3 the minimap's models, 4 a model list (empty here), 5 the route-bit models, 6 the layout models, 7 the point lists | Differ |

Place 1 (the test course, 24130-24164) has one area of 28 models. The
parking area scenes have one area each and a placeholder mesh (8 bytes)
and route (75 bytes).

### The races on a map: the course routes table (checked)

`CourseRoutes::Get` (`sub_821000A0`) is a table of 23 entries the original
builds on its stack each call; it is now SBX's `CourseRoutes` table ("The
course tables" below; stock values in `launcher/engine_tables.cpp`). An
entry is five places (start, up to three lap points, finish), a list of up to
40 sections, and a float (5,400, 8,000, 4,000 or 12,000 for 0-7 in pairs,
2,000 for the rest). Nothing reads the float: the six callers of
`CourseRoutes::Get` (`Route::Reset`, `Route::Set`, `Race::StartPosition`,
`RaceProgress::StartRoute`, `RouteDistance`, `CheckLap`) read the places and
the sections only.

| Course | Start | What runs on it |
|---|---|---|
| 0-7 | 248, 182, 114, 107, 199, 187, 153, 13 (slice 0) | The eight courses on the race map: time attack (type 6, play mode 2, race mode 4), split screen (type 8, race mode 5), online time attack (race mode 7), online versus (0-5, race mode 8), the title's attract race (0-5). |
| 8-10 | Section 0, laps of it | The test course (place 1): the car settings' test run (`car_settings.cpp:1227-1266`). |
| 11-22 | 294, 231, 157, 21, 40, 78 (two each) | The parking areas' own battle routes: rival kinds 4 and 5 (race mode 3), course 11 + 2 x (location - 14) + the item's offset (`Race::RivalLocation`, `race_setup.cpp:790-796`). |

How the race's progress walks the route (`RaceProgress::RouteDistance`) is
a column of SBX's `CourseRouteRules` table, with the place each race loads:
courses 0-5 follow their branch numbers (walk 0, three branches), 6-7 a
branch order (walk 1, 14 branches), 8 a loop ahead of section 0 (walk 2),
9-10 the start alone (walk 3), 11 on the entry's own section list (walk 4).
Before, these were code (`kRouteBranches`, `kRouteBranchOrder`, tests of the
course number). A new race should use walk 4: the others follow branch
numbers the stock map's route gives meaning to.

### Start positions (checked)

`Race::StartPosition` by route number, now SBX's `StartPositions` table (47
rows; row 0 is also any route past the rows):

- 1-13: fixed (section, slice) pairs in code (132, 292, 229, 130, 129,
  131, 128, 137, 134, 136, 133, (42, 30), (68, 50));
- 14-19: the parking areas, the starts of course routes 11, 13, ... 21;
- 20-42: the start of course route (route - 20);
- 43-46: fixed ((0, 10), (0, 0), (40, 40), (40, 400));
- anything else: (135, 0).

A course's own route (route 48, `Route::Set`) is course + 20. For a course
number a package adds (23 on) that would land on the fixed starts from 43,
so its own route is 4096 + the course number instead
(`courses::kAddedOwnRoute`), which starts at the course route's start.

The career's free run starts at the save's location (+6108, a route
number; 14 on a new save). Entering a parking area ends the free run:
`TrackRoute::SpecialSection` (`track_route.cpp:40`, `654-667`) knows the
six parking area sections (293, 230, 156, 20, 39, 77, kind 4) and
`race_states.cpp:623-625` stores location 14 + its index. The career's
race events place their wandering rivals from more fixed sections
(`kOwnStartSections` 284, 218, 153, 107, 44, 66, `race_world.cpp:830`, the
same values as the `EventStartSections` table, which only the split start
reads).

### How each mode sets the course

| Setup | Course | Route | Variant | Where |
|---|---|---|---|---|
| Career (`Race::SetUp`) | 0 | the save's location | the save's mode | `race_setup.cpp:1084-1188` |
| Rival met on the road | 0, or 11-22 for kinds 4, 5 | location's route, or 48 | as career | `race_setup.cpp:967-1081` |
| Time attack, type 6 | list entry 0-7 | 48 | first menu | `type67_lists.cpp:3757-3780` |
| Free run, type 7 | 0 | 0-19 by the list | color menu | `type67_lists.cpp:3784-3815` |
| Split screen, type 8 | list entry 0-7 | 48 | kind menu | `type8_lists.cpp:753-770` |
| Split screen, type 8 colors | 0 | `kColorRoutes` + list | color menu | `type8_lists.cpp:785`, `950-965` |
| Online time attack | row 0-7 | 48 | the setting 0-2 | `online_mode.cpp:571-602` |
| Online versus | session game mode 0-5 (6: random) | 48 | 0 | `online_room.cpp:2158-2220`, `2629-2642` |
| Test run | 8 | 8, 9 or 10 | 0 | `car_settings.cpp:1227-1266` |
| Title attract race | 0-5 | 48 | table | `title_screen.cpp:1794-1823` |

### Layouts: course-specific models, walls and signs (checked)

`Race::CourseLayout` (`scenery_lists.cpp`; the per-course layouts, point
list entries and walls below are SBX's `CourseScenery` table now, with these
stock values):

- race mode 8: course 0-7 to layouts {16, 17, 18, 19, 23, 23, 22, 23};
- race modes 3, 4, 7 or a stage of type 1: course 0-7 to 16-23, 11-22 to
  4-15, 8-10 none;
- race mode 2 (free run): by the course flags: 0x20 layout 2, 0x4 and 0x8
  layout 3, 0x10 layout 1, else 0.

What the layout and the course number switch:

- **Set file 1 entry 6 (the C list, 25 models)**: entry n is on for one
  layout (`kEntryLayouts`, `scenery_lists.cpp:1053`); entry 24 for stage
  races in play modes 3 and 4. Barriers and cones that close a course.
- **Set file 1 entry 5 (the B list, 12 models)**: one per route bit, in the
  order of `kBits` (`scenery_lists.cpp:1024`).
- **Set file 1 entry 7 (the point lists, 20)**: entry n on for a course
  number (`scenery_lists.cpp:1063-1083`: 0-7 in modes 4 and 7, 11-18 and
  19-22 in mode 3). Drawn with the race's start light setting, and as
  markers on the minimap; probably the start lights.
- **Walls** (`WallQuery::IgnoresWall`; the per-course kinds are SBX's
  `CourseScenery.walls`):
  kind 0 always solid; 8, 9, 10 in free run by the course flags (the
  map's closed parts); 16-22 kept for courses 0-6; 23 for courses 4, 5
  and 7; 30-37 for courses 11-18; 38, 39 for 21, 22; 40, 41 for 19, 20
  (only in race modes 3-5, 7, 8 and a stage with wall flags,
  `ModeSkips`); 50-61 by the route bits.
- **The sign arrows' colors**: one of 24 tables of 26 zones
  (`CourseSignFlags`, `race_hud_object.cpp:62-77`, `648-660`).

### Route bits and course flags (checked)

- **Route bits** (race data +24) are set only by the career:
  `Race::SetUp` sets the two bits the weekday gives (`DayRouteBits`,
  `0x820080B4`, by `day % 7`, `race_setup.cpp:1163-1172`). Each bit applies
  its route list (the route file's 12 lists narrow slices), keeps wall
  kind 50 + bit, and shows its B-list model. So closures change by day.
- **Course flags** (race data +20) are the save's unlocked locations
  (+104728, `career.cpp:391`; 0x703 on a new save). Bits 0x4, 0x8, 0x10,
  0x20 open parts of the map: the free run's layout, walls 8-10, the
  minimap's models (1-4 of entry 3, `minimap.cpp:706-716`) and the AI's
  branch masks (`ai_drivers.cpp:4159-4187`). The title's attract race sets
  them all.

### Zones, signs and TV cameras (checked)

- **Track zones** (`track_zones.cpp`): 70 zones, each a list of route
  ranges (start, end, a fork section): SBX's `TrackZoneRanges` table (123
  ranges; the original builds each zone's in its own set-up function). The HUD shows the expressway sign of the
  first zone of 0-31 the car is in (`SignPanels`, 32 rows; arrow colors
  by layout) and the place name of the first of 32-69 (string 1981 +
  zone, `race_hud_object.cpp:124`, `996-1018`). Off on courses 8-10
  (`race_hud_object.cpp:1023`).
- **TV cameras**: 31 zones (`TvZones`, `0x82608B18`: a `BUILD` camera
  path file and a first and last section each), with fork sections in
  SBX's `TvZoneForks` table (the original's set-up code). The race-start view
  is off on courses 8-10 (`camera_modes.cpp:173`).
- **Free run camera zones**: 8 route ranges with a speed, a side and a
  point: SBX's `FreeRunCameraZones` table (code and constants in the
  original).

### AI and traffic (checked; corner meanings matched)

From the route file (data): sections, slices, lane counts, the corners'
speed values and racing line (below).

From code or the executable's tables:

- **Branch masks** (`AiBranchMasks`, 9 lists): by the profile's location,
  the course flags, the car (ids 66, 67, 70 get list 8), or in race modes
  4, 7, 8 by the course number (2-3 list 1, 4 list 2, 5 list 3;
  `ai_drivers.cpp:2483-2520`).
- **Preferred sections** (`AiPreferredSections`, 12 lists of section
  numbers): for rivals of kinds 4 and 5, by location and offset
  (`ai_drivers.cpp:1404-1414`).
- **Fixed sections**: sections 13, 14, 4 and 5 flag the race event's
  stretches (`ai_drivers.cpp:1537-1555`).
- **Branch meanings in code**: 7 and 8 aren't main road
  (`track_route.cpp:693`, the default mask `MainRoadMasks`), 29 is left out
  of the neighbor lists (`race_world.cpp:1752`) and the back links
  (`track_route.cpp:226`); 11 and 12 neighbor only themselves
  (`race_world.cpp:1737`); 7, 8, 13, 14 take the second traffic table
  (`race_world.cpp:1397`); the minimap shows other branches by a switch
  (`minimap.cpp:218-230`).
- **Wanderers' jumps** (race event drivers of two kinds): kept on branch
  11 or 12 or a list of sections, else moved to section 252, 194, 259 or
  201 (`race_world.cpp:1587-1607`, `1636-1637`).
- **Traffic**: 16 models (55-70), picked from two tables of 42
  (`race_world.cpp:1387-1404`); spawned on the route, so any route works.
  The traffic toggle in the menus is race data word 59618.
- **Limits**: the race keeps a 300 x 300 table of section neighbors
  (`RaceRacers::kSections`, `race_setup.h:512`): a route of more than 300
  sections writes past it. A race's passed-sections list holds 256
  (`race_states.h:54`), a course route's list 40.

### Minimap (checked)

Set file 1 entry 3's models seen from above (1-4 of them by the course
flags in the career, all otherwise; `minimap.cpp:693-728`), the point
lists' markers, and the racers. The map's scale is fixed (100,
`minimap.cpp:660`); rival markers show by branch (`BranchShown`).

### Menus (checked)

Every course list is a fixed list in a UI movie, with its rows in code or
small tables:

| Menu | Rows | Data |
|---|---|---|
| Time attack (type 6) | 8 courses, then the added races (scrolling), kind (variant) menu | `Type6CourseStrings` (9), `Type6CourseRecords` (8); added races by `course.<n>.name` ("The time attack list" below); an entry past those reads the stack, as the original |
| Free run (type 7) | 15 items to routes 0-19 | switch in `type67_lists.cpp:3795-3806` |
| Split screen (type 8) | 8 courses; color list 9 items | `Type8CourseStrings`, `Type8CourseRecords`, `kColorRoutes` |
| Online time attack | 8 rows, toggle, setting 0-2 | `TimeAttackCourseStrings`, board ids (below) |
| Online rankings | 8 rows | `RankingCourseStrings`, the map's groups per row in code (`online_ranking.cpp:683-685`) |
| Online room | 6 courses (+ random) | name string 417 + course (`online_room.cpp:2959`) |
| Test run | 3 courses | `car_settings.cpp:1227` |
| Debug "COURSE IN TIMEZONE SELECT" | 3 times | `sub_821899D0` |

The variant appears as a three-item menu (time attack's kind, type 7 and
8's colors, the online setting).

### Online, time attack, records and replays (checked)

- **Online time attack boards**: board (Live view) 1-16 by row and
  toggle (`kCourseIds`, `online_time_attack.cpp:68-69`). The row is the
  course (0-7) and the toggle is traffic: with it set the race's traffic word
  (59618) is 3, 2 or 1 by the setting, else it stays 0 (no traffic;
  `online_mode.cpp`, `SetUpTimeAttackRace`). So course c's board is, without
  traffic, 8, 9, 10, 11, 12, 13, 15, 14 and, with traffic, 1, 2, 16, 3, 4,
  5, 7, 6 (c = 0-7). The setting (0-2) is also the race's variant (time of
  day), which isn't part of the board. Boards are EOS
  leaderboards `V1`-`V16` (`docs/online.md`, "Leaderboards"); a time is
  ranked only while the gameplay fingerprint is stock.
- **Online versus**: the session's game mode context (0-5, 6 random) is
  the course; the host sends it in a one-byte message
  (`online_room.cpp:2629-2642`).
- **Save records**: 22 course records (course 0-10 x traffic on/off;
  `CourseRecords`, `save_data.h:307-325`), copied in for race modes 0
  and 4 (`race_setup.cpp:720-731`). Stats count races per route (14) and
  per mode (3, the variants: `save_data.h:180-182`).
- **Replays**: the header keeps the course, race data +28 and the variant,
  and race data bytes 4-35 (course, route, places, flags, route bits;
  `replay_snapshots.cpp:420-458`).
- **Achievements**: 8 course times (`AchievementCourseTimes`) by course
  number (`achievements.cpp:36-72`). A course a package edited
  (`courses::IsStockCourse` false) earns none (John, 2026-12-12).
- **The time attack records screen** (`NodeScreen::ShowRecords`) lists the
  stock courses' save records only; added races and edited courses keep
  their local records in `course_records.bin` and aren't on it (John,
  2026-12-12).

## Time of day (checked)

The race map's three variants are the time of day: 0 Night, 1 Midnight,
2 Dawn (race data +32, written only by `sub_820FFAB8`; see
`game_data.md`). Each time is a whole set of files, but much of it is
shared or the same:

| File | Night / Midnight / Dawn |
|---|---|
| Collision mesh (23011, 23384, 23757) | Byte-identical |
| Route (23012, 23385, 23758) | Byte-identical |
| Set file 2, entry 0 (the areas) | Byte-identical |
| Set file 2, entries 1 and 2 (light groups) | Differ: 5,280, 1,680 and 1,072 bytes of light-group textures and animations (most at Night) |
| Area light files | Same size; area 0's has the same 825 lights (positions, colors, ranges) at each time, a few bytes differ |
| Set file 1, entry 0 (the course XPR2) | Differ: 95.6, 92.7 and 92.7 MB |
| Set file 1, entries 1-7 | Most differ in content, same sizes |
| Area models (364) | None byte-identical; 167 the same size (median 73 bytes differ, header words repeated every 512 bytes), 197 different sizes |

So the time of day is textures, light groups (lamps, signs, flares) and
small model differences, over one driving surface and one route. The
variant number also drives code:

- The music: `Music::PlayRequested` (`race_sounds.cpp:228-234`) picks one
  of three track lists; a variant past 2 plays none.
- The light kits: dimmer (0.4) at Dawn in a race (`part_draws.cpp:218`);
  `LightKit::BlinkLevel` and `ChaseLevel` use 0.99 at Dawn.
- The color filters: `RaceScene::SetEffectParams` (`race_scene.cpp:600`)
  takes a 44-byte record per course index from `GlowParams` (default
  `OtherGlowParams` past index 7 of kind). All 24 records hold the same 11
  floats, so per-time grading is there but unused.
- The career: the save's mode is the variant (stats per mode, three
  entries; the data tables' events by mode, `career_progress.cpp:154`;
  the parking area scenes' course index).

No per-time sun, ambient or fog table has been found; the race scene's
11 lights (`RaceLights::SetUp`, `sub_8215AF70`) don't read the time.
There is no weather: no rain, wet surface or per-weather table anywhere.

## The route (matched, checked against 23012)

The road as a graph. Loaded once a race (`TrackRoute::Load`,
`sub_820F9D08`) to `0x826B57F0` (+0 the file, +4 the slices' total, +8
the state). The file is big-endian:

```
+0   u32  section count            (295)
+4   u32  corner count             (315)
+8   f32  slice length in meters   (6.25)
+12  u32  offset of the section table (a u32 offset per section)
+16  u32  offset of the corner table  (a u32 offset per corner)
+20  12 × u32 offsets of the route-bit lists
```

`TrackRoute::OnLoaded` (`sub_820F8F30`, checked) turns every offset into a
pointer, applies the route-bit lists (below) and counts the slices
(22,283: 139.3 km of road).

### A section

```
+0   u16  slice count n
+2   u8   kind (low 4 bits): 0 main road (256), 1 (14), 3 (6), 4 (6), 5 (13)
+3   u8   branch number: a bit in the branch masks (1-14, 29 used)
+4   3 × f32  bounds minimum (x, y, z)
+16  3 × f32  bounds maximum
+28  12 links, 4 bytes each: s16 section (-1 none), s16 slice there.
           0-2 forward, 3-5 back, 6 and 8 the sections beside it
+76  12 × 8 signed bytes: the lane each lane ends up in over that link
+124  n × 84-byte slices
then  4 tables of n 12-byte points (x, y, z), one per slice (checked):
      +124 + 84n   the road's edge toward -side
      +124 + 96n   the road's edge toward +side
      +124 + 108n  the outer margin toward -side (the edge plus +16)
      +124 + 120n  the outer margin toward +side (the edge plus +20)
```

Kinds 1-4 are roads the links treat apart (2 and 4 skipped going
forward, 1 and 3 going back), probably ramps, junctions and parking
areas; the six parking area entries are kind 4. The default branch mask
`0xDFFFFE7F` leaves out branches 7, 8 and 29 (`TrackRoute::IsMainRoad`,
`sub_820F8D78`).

### A slice (84 bytes)

```
+0   3 × f32  center
+12  f32  road width (m)
+16  f32  margin beyond the -side edge
+20  f32  margin beyond the +side edge
+24  f32  lower limit across the road (route bits raise it)
+28  f32  upper limit across the road (route bits lower it)
+32  2 × u16  the collision mesh's section and slice here
+36  2 × f32  side direction (x, z)
+44  2 × f32  forward direction (x, z)
+52  (4 bytes, not known)
+56  u8   lane count (low 4 bits): 2 on most of the map, 1, 3 and 4 too
+57  u8   kind: 0, 1, 3, 4, 5 (3 and 4 tested by `TrackRoute::SliceTest`
          and `TrackRoute::SpecialSection`)
+58  u16  count of corners listed here (0-6)
+60  up to 6 × 4 bytes: u16 corner number, u16 slice (where on the
          corner this slice is)
```

A position on the route is (section, slice). `TrackRoute::Follow`
(`sub_820FB560`) keeps a point's position as it moves;
`TrackRoute::LanePoint` (`sub_820F8548`) places cars by lane;
`TrackRoute::Distance` (`sub_820F9158`) gives meters between positions.

### Route bits: closures (checked)

Twelve lists, one per bit of race data +24. For each bit set,
`OnLoaded` changes the listed slices:

```
+0  u16  entry count
+2  u16  mode: 0 raises +24 to the value, else lowers +28 to it
+4  entries of 8 bytes: s16 section, s16 slice, f32 value
```

On the map the lists hold 19-39 slices each, with limits of about 0.44
to 7.2 m across the road. The collision mesh pairs with them: wall kinds
50-61 are kept only when bit (kind - 50) is set, and the mesh has about
31 walls of each; set file 1's B list has a model per bit. So a route bit
closes an entrance or a lane with walls and barriers, and the AI's road
narrows to match. The career sets two bits a day (`DayRouteBits`, above).

## Corners: the AI's speed and line (checked fields, matched meanings)

The AI doesn't drive a fixed line. Each tick it plans up to 80 entries
ahead (one a slice) with an offset across the road, shaped by the
corners listed on the slices it will pass, and sets a target speed
from them. A corner in the route file's +16 table:

```
+0   u16  entry count n (the corner's length in slices)
+2   u16  count of sections in its path (1-6)
+4   f32  sign = the corner's direction (left or right)
+8   f32  t: a blend floor for the speed values below
+12  f32  speed value before the turn-in      +16 f32  room before it (m)
+20  f32  speed value turn-in to apex         +24 f32  room there
+28  f32  speed value apex to exit            +32 f32  room there
+36  6 × s16  the sections the corner runs through (-1 pad)
+48  u16  (not known)
+50  u16  turn-in, slices from the corner's start
+52  u16  apex
+54  u16  exit
+56  n × 8 bytes: u16 section, u16 slice, f32 the line's offset across
          the road at that slice (the racing line)
```

Example, corner 0: 148 slices through sections 5 then 0, values 669.0,
then (669.0, 7.6), (669.0, 7.6), (594.2, 7.6), turn-in and apex at 81,
exit at 144.

How the game uses it (all matched; read in this game's code where noted):

1. **Taking a corner** (`AiPath::AddCornersAt`, `sub_8213D278`, read here):
   a slice's corner list adds a corner to the driver's next 8 only when
   the driver's planned sections (its +5146) match the corner's path at
   +36. A corner belongs to a way through the forks, not a spot.
2. **The line** (`AiPath::PlanCorners`, `sub_8213D0C0`, and its
   `ApproachCorner`, `CornerToEntry`, `CornerToApex`, `CornerToExit`):
   the planned offsets move toward the corner's table offsets (+56) in
   four stretches: up to the corner, to the turn-in (+50), to the apex
   (+52), to the exit (+54, at 0.8 of the step). `AiPath::ApplyCornerLine`
   (`sub_8213A5D8`) copies the table's offsets into the plan.
3. **The speed** (`AiDriver::LimitForCorner`, `sub_821390C0`, read here: it
   loads +8, +12, +20, +28 and +50, +52, +54): for each of the three
   stretches, the pair (value, room) gives a speed through
   `AiDriver::CornerFactor` (`sub_82143D10`, read here):

   ```
   speed = 30 + 10 × sqrt(value - 10) × grip × weight   (value above 10)
           - 10 × (car diagonal - room)                 (room below it)
           at least 30
   ```

   Then `AiDriver::LimitSpeed` (`sub_82137CC8`) adds the distance still
   to go: `+ distance × (100 / speed above 100 km/h, else 1) × brakes`
   (`AiDriver::SpeedOverDistance`, `sub_82143A50`). The target speed is
   lowered to the smallest. That's the braking point: the AI brakes once
   its speed passes the corner's speed plus what it can still lose over
   the distance left.
4. **The car's factors** (`AiDriver::ReadCar`, `sub_821438C0`, read here):
   the car diagonal from the vehicle's bounds (+5136 to +5160); grip from
   vehicle +3900, weight from 2000 / vehicle +3444 (at most 1.0), brakes
   from vehicle +3508 + +3512. These are the vehicle's physics data
   (what each is isn't confirmed here).
5. **The driver**: the skill's halfword +10 scales every target speed by
   1 + p × 0.0025 (`AiDriver::UpdateSpeed`, `sub_82139770`); its +4 is a
   base speed and +6 a throttle cap. The skill comes from the AI profile
   (the driver's +500, its +120; `AiSkill::Load`, `sub_8213E038`).

The value works like a radius: 181 gives about 161 km/h for a car with
both factors at 1.0, 669 about 287 km/h. That it's in km/h is
inferred from the driver's speed (+100) being km/h.

### Forks

Which way a driver goes is code and tables: `AiPath::PreferredSections`
(`ai_drivers.cpp:1404`) picks one of 12 lists of 64 bytes at `0x82008950`
(`AiPreferredSections`; section numbers ending with -1) by the AI
profile's bytes +36 (4-9) and +90. The lists (checked, from the image):

| List | Sections |
|---|---|
| 0 | 248 247 246 291 290 289 288 287 286 |
| 1 | 108-94, 245 244 243 287 286 |
| 2 | 193 198-195 203-199 205 204 209-206 211 231 |
| 3 | 154-151 8-1 170-168 206 211 231 |
| 4 | 246 291 127-125 120-110 146 145 |
| 5 | 216 215 213 214 212 223 221 222 220 219 228 124-122 120-110 146 145 |
| 6 | 276 275 28-25 19 18 |
| 7 | 193 198-195 203-199 205 204 24-22 25 19 18 |
| 8 | 187 194 193 198 49-44 |
| 9 | 154-151 8-1 234-232 271-264 52-50 46-45 44 |
| 10 | 107-94 180-178 224 182 181 185-183 186 192 82-79 76 75 |
| 11 | 276-257 86-83 76 75 |

The branch mask lists (`AiPath::BranchMasks`, `AiBranchMasks`) are in
`.rdata` too.

## The collision mesh (matched, checked against 23011)

Loaded to `0x826B57FC` by `TrackMesh::Load` (`sub_820F7680`):

```
+0  u32  section count (252)
+4  u32  offset of the section table
```

A section:

```
+0   u16  slice count
+2   u16  offset of its outline (8-byte x, z points)
+4   6 links, 6 bytes each: s16 a slice here, s16 another section,
         s16 its slice (-1 unused)
+64  u32  offset of the vertices (12 bytes: x, y, z)
+68  u32  offset of a u16 per vertex (probably an RGB565 color)
+72  u32  offset of the slices (28 bytes)
+76  u32  offset of the faces (12 bytes)
+80  u32  offset of the walls (8 bytes)
```

- A slice: +0 face count, +2 first face, +4 wall count, +6 first wall,
  +12 to +18 the outline's 3 or 4 corners (0xFFFF none), +20 a height,
  +24 two u16 kinds (0, or 30, 31, 32: a track position's flags 2, 4, 8;
  flag 2 is probably a tunnel, which the car sounds' reverb reads).
- A face: 4 × u16 vertices (all quads in this copy), +8 u16 the surface
  kind (0 or 20; 4,870 of 61,989 are 20), +10 0xFFFF.
- A wall: 2 × u16 vertices, +4 u16 kind. 60,071 have kind 0 (always
  solid). The others are switched by `WallQuery::IgnoresWall`
  ("Layouts" above): 2 and 3 by the car and the race mode; 8-10 by the
  course flags; 16-23 and 30-41 by the course number; 50-61 by the route
  bits.

## The set files and areas (checked)

Containers (little-endian count, then offsets; see `game_data.md`,
"Containers"), like the `BUILD` model entries: this is why one TOC entry
holds a whole group of files.

Set file 1 (23383, 113 MB, stored), as `CourseSet::Parse` reads it
(`course_scenery.cpp:880-912`):

| Entry | Night size | What |
|---|---|---|
| 0 | 95.6 MB | XPR2: the course's textures |
| 1 | 10 KB | The sky (drawn around the camera's eye) |
| 2 | 5.6 MB | 45 models: the set's own models, always loaded, drawn within the view's far distance |
| 3 | 77 KB | 4 models: the minimap's map |
| 4 | 16 bytes | An empty list (drawn whole when it has models) |
| 5 | 11.7 MB | 12 models: one per route bit (B list) |
| 6 | 336 KB | 25 models: one per layout, then the stage entry (C list) |
| 7 | 6 KB | Point lists (start lights and the minimap's markers) |

Set file 2 (23013): entry 0 the 5 areas (each its four corners in x and
z, used to stream areas near the camera, and 96-byte model records),
entry 1 the light groups' textures and flipbook animations, entry 2 the
6 light groups (billboards: lamps, flares).

An area's light file (23014...): one entry, a light set (area 0's: 13
groups, 825 lights). A light is 48 bytes: position
(x, y, z), range (12.5, 2.5 or 0), color (RGBA, 0-255 floats), two
sizes. `Lights::FindNearest` gives the 10 nearest to what's being lit
(called from the car draws).

An area model (23015...): entry 0 the model (node and part files, as in
`BUILD`), entry 1 its XPR2: 288 have their own textures, 76 an empty
16-byte XPR2 (they use the course XPR2's textures).

Streaming: at most 16 area models at once in races (`kMaxModelsAtOnce`,
`course_scenery.cpp:114`); each must fit the shared load buffer
(13,107,200 bytes; the largest stock model, 23536, is 12,749,948
unpacked). `Scenery::LimitLargeModels` has a "large model" threshold per
area; the original's is a table of five ({24, 11, 18, 9, 54}), and a course
with more areas read past it. It's SBX's `SceneryAreas` table now (rows by
place and area; "The course tables"), and a course can have up to 1,024
areas (`courses::kMostAreas`; the rest of the code sizes its area lists from
set file 2's count). The stock courses have five.

Pool 0 (the course table row's header asset, e.g. 23009): never loaded. Both
callers of `Scenery::Setup` (the race and the parking area scenes) set its
"has pool 0" flag to 0, so its size is read into a pool with no objects and
no data (`course_scenery.cpp`, `PoolSizes`, `SetupPools`). A new course can
point its header at any asset.

## Hard-coded course values

Everything in native code that's specific to the stock map or its
courses. "Table" means the values are already in an executable table
(`docs/tables/`), changeable by a table patch; "engine table" one of SBX's
own tables (`Source="engine"`, "The course tables" below), changeable by a
table patch the same way; "code" means a C++ constant or switch.

| What | Where | Value | Code or table |
|---|---|---|---|
| Course index = place x 3 + variant | `course_tables.cpp`, `RaceCourseIndex` | 3 variants a place; one for every time when `CoursePlaces.variants` is 1 | Code and engine table |
| Place 1 for courses 8-10 | `CourseRouteRules.place`, read by `courses::PlaceOf` (scenery, collision, glow) | 8, 9, 10 | Engine table |
| The course table | `Courses` (`tables::kCourseTable`), `CoursePlace*` | 24 rows, ids | Table (growable; the records aren't) |
| Parking area scenes' index | `location_screen.cpp`, `SceneryIndex` | (row + 2) x 3 + mode | Code |
| Course routes (start, laps, finish, sections) | `CourseRoutes` | 23 entries | Engine table |
| Own route = course + 20 (route 48) | `courses::OwnRoute` | 48, 20; 4096 + course for an added course | Code |
| Fixed starts | `StartPositions` | routes 1-13, 43-46, default (135, 0) | Engine table |
| Location to route | `race_setup.cpp:936` | {20, 22, 24, 25, 31, 33, 35, 37, 39, 41} | Code (from a jump table) |
| Parking area to battle course | `race_setup.cpp:790-796` | 11 + 2k + offset | Code |
| Weekday closures | `race_setup.cpp:945`, `1166` | `DayRouteBits` | Table |
| Route race counts | `race_setup.cpp:1176-1186`, `save_data.h:182` | routes 0-13, 14-19 | Code, save layout |
| Parking area entries | `ParkingAreaEntries` (`TrackRoute::SpecialSection`); `race_states.cpp` | sections 293, 230, 156, 20, 39, 77; location 14 + n | Engine table (the location base: code) |
| Main road branches | `track_route.cpp:226`, `693`; `MainRoadMasks` | 7, 8, 13, 29 | Code and table |
| Progress walk per course | `CourseRouteRules.walk`, `branches` | branches for 0-5, order for 6-7, loops for 8-10 | Engine table |
| Course layouts | `CourseScenery.layout_mode8`, `layout`; free run's by the course flags in `scenery_lists.cpp` | mode 8, modes 3/4/7; mode 2 | Engine table (mode 2: code) |
| C-list entry per layout | `scenery_lists.cpp:1053` | 24 entries | Code |
| B-list entry per route bit | `scenery_lists.cpp:1024` | 12 bits | Code |
| Point list entry per course | `CourseScenery.points_modes_4_7`, `points_mode_3` | 0-7, 11-22 | Engine table |
| Walls per course | `CourseScenery.walls` (`WallQuery::IgnoresWall`) | kinds 16-23, 30-41 | Engine table (kinds 2, 3, 8-10, 50-61: code) |
| Large model thresholds | `SceneryAreas` (`Scenery::LimitLargeModels`) | 5 areas, every place; up to 1,024 areas | Engine table |
| Track zones | `TrackZoneRanges`; the 70 zone objects in `track_zones.h` | 70 zones, 123 ranges (16 a zone at most) | Engine table (zone count: memory layout) |
| Sign zones and place names | `race_hud_object.cpp:941`, `953`, `1003`, `124` | 0-31, 26 flags, 32-69, string 1981 | Code |
| Sign panels | `SignPanels`, `SignColors` | 32 zones | Table |
| Sign arrow colors by layout | `race_hud_object.cpp:62-77`; `CourseSignFlags` | 24 tables | Table (offsets in code) |
| Signs off on 8-10 | `CoursePlaces.zones` (place 1: 0), `race_hud_object.cpp` | 8, 9, 10 | Engine table |
| TV camera zones | `TvZones`, `TvZoneList` | 31 | Table |
| TV zone forks | `TvZoneForks` | 12 zones' sections, 55 rows (64 a zone at most) | Engine table |
| No race-start view on 8-10 | `CoursePlaces.tv_cameras` (place 1: 0), `camera_modes.cpp` | 8-10 | Engine table |
| Free run camera zones | `FreeRunCameraZones` (`race_mode_zones.cpp`) | 8 zones, positions, speeds | Engine table (8: memory layout) |
| AI branch masks | `AiBranchMasks`; `ai_drivers.cpp:1366`, `2483-2520`, `4159-4187` | 9 lists; course 2-5 switch; cars 66, 67, 70 | Table and code |
| AI preferred sections | `AiPreferredSections`; `ai_drivers.cpp:1404-1414` | 12 lists | Table |
| Race event stretches | `ai_drivers.cpp:1537-1555` | sections 13, 14, 4, 5 | Code |
| Race event starts | `race_world.cpp:830-833`; `EventStartSections`, `EventSplitStarts` | 284, 218, 153, 107, 44, 66 | Code (copies of the table) |
| Wanderer jumps | `race_world.cpp:1587-1607`, `1636-1637` | branches 11, 12; ~30 sections | Code |
| Traffic tables by branch | `race_world.cpp:1387-1404` | branches 7, 8, 13, 14 | Code |
| Neighbor branches | `race_world.cpp:1737`, `1752` | 11, 12, 29 | Code |
| Section count limit | `race_setup.h:512`, `race_states.h:54` | 300, 256 | Code (memory layout) |
| Minimap models by course flags | `minimap.cpp:706-716` | 1-4 | Code |
| Minimap branches shown | `minimap.cpp:218-230` | branch switch | Code |
| Music by variant | `race_sounds.cpp:228-234` | 0, 1, 2 | Code |
| Light kit at Dawn | `part_draws.cpp:218` | variant 2 | Code |
| Glow per course index | `race_scene.cpp:52-53`, `600-606`; `GlowParams` | 24 + 1 | Table |
| Time attack menu | `type67_lists.cpp`; `Type6CourseStrings`, `Type6CourseRecords` | 8, then the added races | Code and table |
| Free run menu | `type67_lists.cpp:3795-3806` | 15 items | Code |
| Split screen menus | `type8_lists.cpp:785`, `958`; `Type8CourseStrings`, `Type8CourseRecords` | 8, 9 | Code and table |
| Online time attack boards | `online_time_attack.cpp:68-69` | 16 boards | Code |
| Online rankings rows | `online_ranking.cpp:683-685`; `RankingCourseStrings` | 8 | Code and table |
| Online versus courses | `online_room.cpp:2174`, `2637` | 0-5, random % 6 | Code |
| Online versus course names | `online_room.cpp:2959` | string 417 + course | Code |
| Test run courses | `car_settings.cpp:1227-1240` | routes 8, 9, 10 | Code |
| Attract races | `title_screen.cpp:1794` | 6 | Code |
| Achievement course times | `AchievementCourseTimes`; `achievements.cpp:36-72` | 8 | Table |
| Save course records | `save_data.h:307-325` | 22 = 11 courses x 2 | Save layout |
| Save stats per variant | `save_data.h:180` | 3 | Save layout |

## Adding courses

### (a) A new variant of an existing place

A different time of day (or a "weather" look) over the same road. The
stock variants already share the mesh and the route, so a new variant is
visual files only.

| Piece | What's needed | How |
|---|---|---|
| Files | Set file 1, set file 2 (entry 0 can be a copy of the place's), one light file and the models per area | New files by key (virtual ids from 24368); the stock mesh and route ids reused |
| Course record | 80 bytes pointing at those ids | Made by the registry in the content arena (a table patch can't name a new file's id: ids are given at load) |
| Course index | A row past the 24 | `Courses` read through one accessor (three sites) |
| Variant number | The code reads it for music, light kits, glow, the career's mode, the scene index | Keep race data +32 at a stock value (the variant's **base time**); the registry keeps which addon variant is on beside it |
| Glow / grading | 11 floats | In the variant's file (the stock records are all the same) |
| Music | By the base time | Nothing, or a later per-variant music list |
| Weather | No rain or wet code exists | Visual only (textures, light groups, glow); wet grip would be a surface grip change, which is gameplay |
| AI, traffic, zones, signs, TV, minimap | Same road | Nothing (minimap models come from set file 1 entry 3: copy the place's) |
| Menus | A fourth item in the three-item time menus needs UI movie work | First cut: pick the addon variant in place of a stock time (launcher or F4), see the open questions |
| Online, boards, records, replays | The board and the save records don't include the variant | A visual-only variant (stock mesh and route, files not marked gameplay) doesn't change the gameplay fingerprint, so it could stay ranked; the replay keeps the base time and needs the variant's key in its key file to look the same |

### (b) A new place (a new map)

| Piece | What's needed | Data now / must move to data |
|---|---|---|
| Files | Header (never loaded: any asset), mesh, route, set file 1 (XPR2, sky, set models, minimap models, B and C lists, point lists), set file 2, areas (light file + models) | New files by key; the shared load buffer limit per model; up to 1,024 areas, with `SceneryAreas` rows for the place's large-model thresholds |
| Course record and index | Its own place's rows | As (a) |
| Route file | Sections, slices, corners (AI speed and line), 12 route-bit lists (may be empty) | Data; must keep the branch rules (7, 8, 13, 14, 29, 11, 12 mean something to the code) and stay under 300 sections |
| Collision mesh | Faces with surface kinds, walls (kind 0, or the switched kinds) | Data; switched wall kinds are tied to stock course numbers, so a new map uses kind 0 or the route-bit kinds 50-61 |
| Races on it | Start, laps, finish, path | Rows in `CourseRoutes` and `CourseRouteRules` (its place, walk 4 and its section list): done ("The course tables") |
| Starts | Start positions | The race's own route starts at its course route's start; `StartPositions` rows, and `CoursePlaces`' start for a free run on the place: done |
| Layouts | C-list entries, sign arrow colors, walls | `CourseScenery` by course (done); a new course can have no layout (-1, the default past the rows) |
| Zones, signs, place names | Optional | `CoursePlaces.zones` 0: no signs (as courses 8-10; done); the race map's zones are `TrackZoneRanges` (done); a place of its own needs them by place (the 70 zone objects are fixed) |
| TV cameras | Camera path files and zones | Optional, none by default: `CoursePlaces.tv_cameras` 0, chase and car cameras only (done); `TvZones` per place for a place with them |
| Free run camera zones, parking areas, race events, wanderers | Career free run only | Keep new places out of the career's free run (first cut) |
| AI | Corners from the route; branch masks and preferred sections only matter for career rivals | Branch-mask choice by course number must become a column of the course's row |
| Traffic | Spawns on any route | Nothing (the branch-7/8/13/14 table pick follows the route's branch numbers) |
| Minimap | Set file 1 entry 3 and the point lists | Data; the course flags count (1-4) applies in the career only |
| Menus | Course names and the course lists | The UI movies' lists are fixed rows: a first cut uses a separate picker (below) |
| Online versus | The course is one byte, 0-5 | A key message as for addon cars (both PCs need the same package and hash) |
| Leaderboards | Boards 1-16 are stock courses; any `BUILD_CRS` change unranks | Addon courses unranked (local records only), unless John wants EOS boards per key |
| Save records | 22 fixed slots | Addon course records by key in the sidecar save (`TXR_DATA_1.SBX`) |
| Replays | Course numbers in the header | The course's key and hash in the replay's key file; a replay whose course is missing doesn't load |
| Achievements | Stock courses | Never for addon courses |

## The course tables

What native code reads about courses goes through one place,
`game/course_tables.h` (`game::courses`): the course table (`Courses`, the
image's, now growable) and four tables SBX defines itself. The original
builds these on its stack or tests them in code, so they were never data in
the executable; TABLES.xml lists them with `Source="engine"` and no
address, their stock values are in SBX's code (`launcher/engine_tables.cpp`,
the same for every disc), and otherwise they work like the image's tables:
the install dumps them (`ASSETS/TABLES/SBX/<Name>.xml`; a missing file reads
as the stock rows), packages patch them and add rows, and the gameplay
fingerprint hashes them (all four are `Gameplay="true"`). The engine lays
each one out whole in the content arena, stock rows then added rows
(`launcher/table_dump.h`, "Engine tables"; `game/table_refs.h`).

| Table | Rows | What |
|---|---|---|
| `CourseRoutes` | 23, by course number, growable | The races: five places (start, laps, finish), the path's sections, the unread float. The rows of `CourseRoutes::Get`. |
| `CourseRouteRules` | 23, by course number, growable | The place a race loads (0, or 1 for 8-10) and its progress walk (0 branches, 1 branch order, 2 loop, 3 start only, 4 section list) with its branches. |
| `StartPositions` | 47, by route number, growable | A section and slice, or a course route whose start it is (routes 14-42). Row 0 is the default for any other route. |
| `CoursePlaces` | 8, by place | Its course table rows (3 by time of day, or 1 for every time), whether it has route zones (signs, place names) and TV cameras (the race-start view), and the start a race uses when it loads this place for a route of another (below). |
| `CourseScenery` | 23, by course number, growable | What the course switches on the map: its layout in race mode 8 and in race modes 3, 4, 7 (the C-list models, sign arrow colors), its point list entry (start lights, minimap markers) and up to four switched wall kinds it keeps. Courses past the rows have none. |
| `SceneryAreas` | 5, growable | `Scenery::LimitLargeModels`' threshold by area: a row for a place (course table row / 3) wins over one for every place (-1); the stock five are for every place; an area with no row has no large models. Not gameplay. |
| `TrackZoneRanges` | 123, growable | The race map's 70 track zones' route ranges (0-31 the expressway signs, 32-69 the place names), each zone's in its set-up order; 16 a zone at most. Not gameplay. |
| `TvZoneForks` | 55, growable | The sections each TV camera zone's range takes at forks, in order; 64 a zone at most. Not gameplay. |
| `FreeRunCameraZones` | 8 | The career free run's camera zones: start, excluded sections, speed, side, point. Not gameplay. |
| `ParkingAreaEntries` | 6 | `TrackRoute::SpecialSection`: each parking area's entry section (on a slice of kind 4). |

With the stock tables every reader gets what the code it replaced did (the
same bytes for `Race::CourseIndex`, `RaceScene::LoadScenery`,
`TrackCollision::Load`, `LocationScreen::LoadScenery`,
`RaceScene::SetEffectParams`' place and variant, `Race::StartPosition`,
`RaceProgress::RouteDistance`, `RaceHud::UpdateSigns`, the camera
director's race-start view, `Race::CourseLayout`, `PointList::IsEntryOn`,
`WallQuery::IgnoresWall`, `Scenery::LimitLargeModels`, the track zones' and
TV cameras' set-ups, the free run camera zones and
`TrackRoute::SpecialSection`; the zone tables keep each zone's order, so the
ranges are built in the original's order on its frames). Tables mode stays byte-exact: the engine tables
aren't in the image (`tools/derex/image_coverage.py`).

### New races on the stock map

A package adds a race with a row in `CourseRoutes` and the row of the same
number in `CourseRouteRules` (course numbers from 23 on): place 0, walk 4
and the path's sections, start and finish; laps as the stock rows do them.
The course-number switches treat it as "none": no course layout (C list),
no point list, no switched walls of kinds 16-41, signs and TV by its place.
Its own route is 4096 + the course number (`courses::kAddedOwnRoute`), since
course + 20 lands on the fixed starts from 43 on.

It's picked from the time attack's list ("The time attack list" below) or
with the debug time attack course. Rows past the stock ones need the race's
other code paths to handle a course number they don't know; those that index
by it unchecked, as the original, are the save's course records (handled:
local records, below) and the online time attack boards (only courses 0-7
reach them).

### Editing stock races

A package can patch the stock races' rows as well as add races (John: full
game rebalances as well as new or remixed content). The course tables that
change a race are gameplay tables, so a package that edits one is unranked
(the gameplay fingerprint). A stock race whose `CourseRoutes` or
`CourseRouteRules` row differs from SBX's stock row keeps its records beside
the saves ("Local records"), not in the save's slots: the save only ever
holds stock times (`courses::IsStockCourse`, logged once per edited course).
Not covered yet: the achievement course times (`AchievementCourseTimes`) still
count on an edited stock course.

### The time attack list

The time attack's course list (type 6, `Type6ListScreen`) has its 8 stock
rows, then one row per added race (`CourseRoutes` rows from 23 on, in order);
it scrolls as the stock list does (6 shown). An added row's name is the
string `course.<number>.name` from the package's `STRINGS/` (blank, logged,
without one); it shows no map nodes (its record set is -1). The down mark
counts the added rows. Picking one races that course
(`Type6ListScreen::SetUpRace`); its records are local. With no added races the
list is the original's. The time attack records screen (`Type6NodeScreen`)
keeps the 8 stock courses.

### Debug settings (F4, Game > Debugging)

- `debug_course_map` (off, or a course table row): the map the menus' free
  run (type 7: play mode 3, race mode 6) loads, taken when that race is set
  up and cleared by `RaceData::Reset`. Rows 0-2 are the race map by time of
  day, 3 the test course. Loading another place than the course's own also
  starts the race at that place's `CoursePlaces` start, turns the course
  layout off and follows the place's zones and TV cameras (the test course
  has neither). A replay of such a run loads the stock map: the setting
  isn't in the replay.
- `debug_time_attack_course` (-1, or a `CourseRoutes` row): the course the
  menus' time attack (type 6) races in place of the picked one, any row:
  stock 0-22 or added. Courses 8-10 share the save's test run records.

### Local records

The save keeps 22 course records, courses 0-10 with and without traffic
(`CourseRecords`). A race on a course past 10 in race modes 0 and 4 (the
time attack) would read and write past them; instead its record is kept in
`course_records.bin` beside the saves (the profile's folder, else the saves'
content root), keyed by a hash of the course's `CourseRoutes` and
`CourseRouteRules` rows and the traffic, so an edited course starts a new
record. Local only: never ranked, not in the save, not online.

## The plan: milestone 11, the course registry

### Design

Following the car registry (`docs/modding.md`, "Adding a car";
`src/game/car_registry.h`):

- **Packages name courses by key; the loader gives the numbers.** A
  package adds a variant to a stock place, or a place with its own
  variants and races:

  ```xml
  <Mod Id="c1_rain" Name="C1 rain" Version="1.0">
    <CourseVariant Key="MAP_RAIN" Place="MAP" Base="Midnight" Path="COURSES/MAP_RAIN/VARIANT.xml"/>
    <Course Key="HAKONE" Path="COURSES/HAKONE/COURSE.xml"/>
  </Mod>
  ```

  `VARIANT.xml`: its files by key (set files, per-area light file and
  model range or a folder of models), its glow floats, optionally its
  own music list. `COURSE.xml`: the place's files, its variants (each with
  a base time), and its races (start, laps, finish, section list, a
  branch-mask row, traffic on or off, a name string key), optionally
  zones, start positions and TV zones.
- **Ids**: addon places from 64, course indexes from place x 3 (the
  stock formula, the courses table grown past row 24), course numbers
  (races) from 1024, like car ids. Nothing keeps a number: saves,
  replays and online carry the key and a content hash.
- **The stock numbers keep their meaning.** Race data +32 stays 0-2 (the
  base time) so the music, light kits, career mode and save stats work as
  they do; race data +4 for an addon race is its number from 1024, which
  every course-number switch already treats as "none" (no layout, no
  walls of the switched kinds, no point list, no signs) once the few
  unguarded reads (`CourseRoutes::Get`, `RaceProgress::RouteDistance`) go
  through the registry.
- **Accessors in one place** (`game/course_registry.h`): `CourseEntryOf`
  (the scenery and collision ids for the race), `CourseRouteOf` (any
  course number), `StartPositionOf`, `CourseLayoutOf`, `ZonesOf(place)`,
  `IsAddonCourse`. The native sites in "Hard-coded course values" read
  through them; stock values come from tables, so a stock course reads
  the same bytes as now.
- **Gameplay**: a course's mesh and route are gameplay files; its visual
  files aren't. Addon courses are never ranked; a visual-only variant
  over a stock place leaves the fingerprint alone.
- **Selection, first cut**: no UI movie changes. The stock menus keep
  their rows; a launcher or F4 setting picks an addon variant to show in
  place of a stock time, and an "Addon courses" list (launcher, or a
  small SBX screen) starts a free run, time attack or split screen race
  on an addon course.

### Steps

Sizes: S under 300 lines, M 300-800, L 800-2,000 (native code, tools and
tests; not counting the content tools).

1. **Trace the gaps** (S). Done in part: the course routes' float is read
   by nothing (its six callers are listed above); which point list entry is
   which is `PointListIsEntryOn`'s (entries 0-7 courses 0-7 in race modes 4
   and 7; 8-15 courses 11-18, 16-19 courses 21, 22, 19, 20 in race mode 3).
   Resolved since: pool 0's header asset is never loaded (above, "The set
   files and areas"); which online board is which course and traffic
   ("Online, time attack, records and replays"); the course record sets'
   node values: `Type6CourseRecords` and `Type8CourseRecords` (the same
   rows) set the list's paired node table (`PairedNodeTableSetPairs`:
   words 1, 2, 0, 3 to pairs 0-3). Pairs 0 and 1 are the map pieces (movie
   nodes) shown for the course (courses 0-1 node 0, 2-3 node 2, 4 nodes 5
   and 25, 5 nodes 6 and 26, 6 node 3, 7 node 4), pair 2 the course's own
   animation (its number), pair 3 the marks drawn on pair 0's node (2 or 3:
   the course pairs on one road differ only in it, so it's probably the
   direction; 0 none); bit 0 of the fourth word is also the list's two info
   flags. The courses' names are the game's strings (string ids in
   `Type6CourseStrings` and the others): not copied into SBX's docs.
2. **Stock course data to tables** (M). Done for the races and their starts:
   `CourseRoutes`, `CourseRouteRules` (the place and the walk),
   `StartPositions` and `CoursePlaces` ("The course tables" above), SBX's
   own engine tables, read through refs; then `CourseScenery` (layouts,
   point lists, walls), `SceneryAreas`, `TrackZoneRanges`, `TvZoneForks`,
   `FreeRunCameraZones` and `ParkingAreaEntries`. Still code: the free run's
   layout by the course flags, the location-to-route jump table, the race
   event stretches and starts, wanderer jumps, branch meanings, the
   minimap's switches, the online and split screen menus (each by place
   once a second map has them).
3. **One course accessor** (S). Done: `game/course_tables.h`
   (`EntryOf`, `RaceCourseIndex`, `RacePlace`, `RouteOf`, `StartOf`, ...)
   at every `Courses` reader and course-number test it replaced; `Courses`
   growable. `LimitLargeModels`' thresholds by place and area
   (`SceneryAreas`), up to 1,024 areas a course.
4. **The registry** (L): `launcher/course_addons.*` (the package format,
   parse and checks, shared with the launcher and `--validate-mods`:
   route section count, branch numbers, corner tables in range, mesh
   offsets, area count, model sizes against the shared buffer) and
   `game/course_registry.*` (keys to numbers, records in the content arena
   with the new files' ids, content hashes).
5. **Variants** (M): the addon variant beside the race data (set by the
   picker, cleared by `RaceData::Reset`), `CourseEntryOf` takes it; glow
   and music by variant; the replay key file carries it.
6. **Addon races and places** (L): addon course numbers through
   `CourseRouteOf` and the progress walk (section-list form), starts,
   layout -1, signs and TV off without zones, branch masks from the row;
   the picker screen or launcher list; free run, time attack and split
   screen first.
7. **Saves, replays, online** (M): course records by key in the sidecar
   save; the replay key file's course entry; online versus sends the
   course key (a message like type 40) and refuses a missing or different
   course; addon courses never ranked.
8. **Samples and docs** (S): `tests/addon_courses/` with a variant that
   repacks a stock time under a key and a place that is the test course
   under a key; `docs/modding.md`, "Adding a course".

The content tools (writing a route with corners, a collision mesh and set
files from Blender) are the long pole and live in sbxr_tools; the engine
side can be built and tested with repacked stock files first.

## Decisions and open questions

Decided (John):

- Menus: an F4 debug "load course as map" first (done: `debug_course_map`);
  rows in the game's own menus later.
- Career: addon courses later, possibly as careers of their own, or in
  forks.
- Weather: tabled; to be redone later as a mod (no rain or wet code
  exists).
- Modes for new places: free run and time attack first.
- Leaderboards: local records only for addon courses (done for courses past
  the save's slots).
- New races on the stock map: yes (done as table rows; picked through the
  debug time attack course for now).
- Routes as tables now; a course editor later (standalone in sbxr_tools, or
  the Blender plugin).
- TV cameras optional; the default is none (chase and car cameras only).
- (2026-12-12 evening) Packages can edit stock races and add new ones: the
  goal is full game rebalances as well as new or remixed content (done:
  edits are unranked and keep their records beside the saves).
- Areas: not a hard five; extendable with a safe limit (done: `SceneryAreas`,
  up to 1,024 areas).
- Added races in a scrolling time attack list (done: "The time attack
  list").
- Wanderers (quest mode): the same goals later (add and replace them),
  maybe with a reorganization of the strings to link their data; tabled
  until the native code is fully owned ("Wanderers" below).

Open:

1. Should an edited stock course still count for the achievement course
   times?
2. Should the time attack records screen list the added races too (their
   records are local)?

## Wanderers (tabled)

What adding or replacing quest mode wanderers would need, from what the
native code shows today (not changed; not traced in full):

- **Their data**: the career's rival data is archive data loaded at
  `DataTables::Load` (the rival builds, events and rewards); a wanderer's
  car, look, skill and where it appears (by location) come from there, and
  its name and lines are string ids in the stock ranges. Adding one means a row past the stock records, its strings
  by key (`new_content::Strings()`) and its car by key (the car registry), so
  the career data needs the key-to-id step the car keys need.
- **Where they drive**: the AI's preferred sections (`AiPreferredSections`,
  12 lists by location) and branch masks; their jumps back onto the road are
  code (`race_world.cpp`, branches 11 and 12 and about 30 sections: "AI and
  traffic"). A table of those, by place, is the first step.
- **Progress and saves**: which wanderers are met and beaten is bits in the
  save's fixed layout, so added ones go in the sidecar by key, as addon
  cars do; the stock save keeps the stock bits only.
- **Strings**: their names, titles and dialogue are separate string ids with
  no link between them; John suggests reorganizing the strings so a
  wanderer's data connects (one key per wanderer, its texts under it).

## For mods, native code and the tools

- The races, their starts and walks, the places' flags, what a course
  switches on the map, the area thresholds and the race map's zones are
  table patches on SBX's course tables ("The course tables"): edit a stock
  race or add one (`CourseRoutes` and `CourseRouteRules`, the same row
  number; `CourseScenery` too for its layout and walls). The ones that change
  a race are gameplay tables: a package that changes them is unranked.
- Any course file can be replaced with the patch loader
  (`PATCH_DATA/BUILD_CRS/`; `game_data.md`, "Patch data") or a
  package's `BuildCrs` folder. A model must still fit the shared load
  buffer (above). Every replaced `BUILD_CRS` id is a gameplay file, so a
  package that replaces one is unranked.
- More models in an area need more ids: an area's models are one
  continuous id range in the course table, and their records are in set
  file 2. Until M11, that means taking over stock ids.
- One route and one mesh serve all three times. A new time of day needs
  only visual files: set files, light files and area models.
- Speed and brake changes: the corner values (+12, +20, +28) and rooms
  (+16, +24, +32) per stretch, the turn-in, apex and exit slices, and
  the line's offsets. Safest as an override applied after
  `TrackRoute::OnLoaded` (the same step that applies the route bits), or
  per driver through the skill's speed scale. Replays and online need
  every player to have the same values.
- sbxr_tools: the route's slices, edges, margins and corners (colored by
  speed) can be drawn over the BUILD_CRS 3D view from the files alone.
  The area models' 16-byte entries are empty XPR2s; their textures are
  in set file 1's XPR2 (the "course XPR link" it's missing).

## COURSE.xml

A course's folder under `PATCH_DATA/BUILD/TXR/BUILD_CRS/` can hold a
`COURSE.xml` for what the game's files have no place for. It's read each time
the course set loads (`src/game/course_options.cpp`), from beside the file
the course's set file 2 (the areas) is served from, so it counts only for that
course. `sbxr port-course` writes one for maps of other games.

```
<Course>
  <Fog Color="#000000" Start="5" End="75" Hide="600"/>
  <Scenery DrawDistance="600"/>
  <Reflections Lift="0.4"/>
  <Minimap Zoom="10"/>
</Course>
```

- **Fog**: the course's scenery fades to the color from Start to End (meters
  from the camera), is all that color past End, and isn't drawn past Hide
  (End when it's left out), so the sky shows there. What's
  added to the picture or subtracted from it fades to nothing. Only the
  scenery's shaders have it (pairs 2000 to 2027: `course.frag`,
  `course_projected.frag`, with `course_fog.glsl`): not the cars, the lamps'
  flares or the sky.
- **Scenery**: how far the area models are loaded and drawn, in meters, in
  place of `--draw_distance` ("Draw distance" below).
- **Lights** (`<Lights Distance="100"/>`): how far the lamps' glows are
  drawn, in meters; they fade over the last 40%. Left out, it's the draw
  distance: past that no hill is there to hide them, and they hang in the
  sky. The game's own courses draw them up to 1,000 m.
- **Reflections**: how many meters above the car's place its reflection map is
  seen from. The game's own is some 10 cm over the road, which a road that
  bends up and down can put under it.
- **Minimap**: how much larger than the game's it's drawn. The overhead
  view's height (8,000 m) is divided by it; the markers keep their size.

## Draw distance

`Scenery::CollectModels` lists the models up to the main camera's far plane
(5,000 m) + 50, but only the 16 nearest are kept (`Scenery::PoolSizes`).
On the race map the 16 reach 800 m at the middle place of the route (510 m at the
densest 5%), far short of the far plane.

`--draw_distance` (Graphics, Game; meters, 100 to 5,000; 0, the default, is the
game's rule) or the course's `COURSE.xml` lists the models within that distance
instead (to their box, not its corners), and keeps up to 64, all a visible
area's record has room for. They're added two at a time while at
least 112 MB of physical memory is free, and given back below 64 MB; the
log says when that holds it ("scenery: draw distance"). Race map, from the files:

| Models kept | Reach (middle) | Their files (middle, most) |
|---|---|---|
| 16 | 800 m | 33, 66 MB |
| 32 | 1,530 m | 67, 117 MB |
| 48 | 2,120 m | 110, 162 MB |
| 64 | 2,720 m | 142, 192 MB |

The render queue's lists (4,096 entries, now 16,384) and the command list
(512,000 slots, now 1,536,000) were made larger for it: what doesn't fit isn't
drawn. The far plane stays, so the sky and depth are the game's.

## Shadows of cutouts

A material's `pass_mask` (+404; +412 of a model file's record) says which
passes it's drawn in. Bit 0x1 is the headlights' shadow map, drawn with
positions only (`Model::RecordShapeDepth`): no texture, so a tree or a fence
with it casts its whole plane. The game's trees don't have the bit and cast
nothing; a few of its fences and signs do.

Bit 0x4 is ours. No material of the game's has it. `SceneryDrawCutoutDepth`
draws those into the same shadow map with their first texture and the alpha
test (pair 2000's shaders), so the holes let the light through. Ported courses'
cutouts have 0x4 and not 0x1; a mod's course can do the same. It works for the
opaque group's materials with alpha (`has_alpha`) and a texture.

## Not known yet

- Corner +48 and the meaning of t (+8); slice +52.
- What the model differences between times are (vertex colors,
  light-group links, extra shapes in the 197 of other sizes).
- Which bytes of the light files differ between times.
- Surface kind 20, and the vertices' u16.
- The 16-byte pairs in BUILD_CRS 24167-24250.
- What the course headers' assets hold (e.g. 23009 and 23010;
  `game_data.md`, "The course table"). The game never loads pool 0's
  (above), so it doesn't matter to a new course.
- The courses' names (the game's strings; not copied).
