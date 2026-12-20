# The loose layout

The game's archives as loose files in named folders, laid out as the files might have been
before packaging, so modders and people poking around can find a car's model, a course's area or
a menu screen by browsing. Three places use the same layout:

```
ASSETS/DATA/BUILD/          the launcher's unpacked game data (stock); BUILD_CRS beside it
ASSETS/DATA/BUILD/TXR/      the packed archives (BUILD.DAT, BUILD.TOC, ...): kept, the fallback
PATCH_DATA/BUILD/           SBX's patches (an on/off set, --patches); BUILD_CRS beside it
ADDON_DATA/<package>/BUILD/ a mod package's files (docs/modding.md)
```

`PATCH_DATA` stays a generic set of patches, not a copy of `DATA`: nobody needs to write into
`DATA`, and the stock data is checked and put back from the disc (below).

## How the engine serves it

The overlay (`src/hooks/overlay.cpp`, [game_data.md](game_data.md), "Patch data") reads each
archive folder's master TOC (`BUILD.xml`, `BUILD_CRS.xml`) and the TOCs it names, and serves every
id they list from its loose file. Its layers, the last one winning for an id: `DATA`'s unpacked
folders, `PATCH_DATA`, the enabled packages in the mod list's order, then the languages. An id no
layer has is read from the packed archives, so the loose folders can be partial (the courses are
left packed by default).

- `DATA/BUILD` and `DATA/BUILD_CRS` are served only once the launcher has finished them (their
  `LOOSE.tsv` is there), with `--loose_data` on (default). The course folder isn't used while the
  course source is the other disc's archive (`ITC_BUILD_CRS.DAT`).
- The served paths go in the content arena (`system/content_arena.h`, `AllocateLate`: about
  450 KB for both folders), not the game's heap; if the arena has no room they fall back to it.
- The log has one line per folder (files and TOCs) and per layer ("PATCH_DATA: N ids over
  DATA's"); `--log_patch_loads` lists each id and each load. A conflict between two packages is
  always logged.
- `PATCH_DATA`'s folders moved from `PATCH_DATA/BUILD/TXR/BUILD` and `.../TXR/BUILD_CRS` to
  `PATCH_DATA/BUILD` and `PATCH_DATA/BUILD_CRS`. The old layout is read, with a log line, while a
  `PATCH_DATA/BUILD/TXR` folder exists; `tools/derex/move_patch_data.py <PATCH_DATA>` moves a
  folder (the TOCs need no change: every file keeps its path below the archive folder).

## The tree

Paths are from the archive folder. Car keys are `KEYS.xml`'s model block labels.

```
BUILD/
  BUILD.xml                    the master TOC: one <Toc> per top folder
  CARS/
    CARS.xml                   <Toc> per car
    Z33/
      Z33.xml                  the car's TOC
      GARAGE/                  set a: body.xpr, interior.xpr, model.node, PARTS/fb_00.part ...
      RACE/                    set b: the same, PARTS/shadow.part ...
      COCKPIT/                 set c: the cockpit view's body and parts
      WHEEL/                   the car's stock wheel: textures.xpr, set_a.part, set_b.part
  TRAFFIC/LORRY/ ...           textures.xpr, model.node, body.part ... bundle.dat
  WHEELS/TA00/ ...             the aftermarket wheels; COMMON/brake_calipers.part
  TIRES/tire_00/, tire_01/
  GLOBALS/
    TABLES/                    car_specs.bin (72), wheels.bin (73), aero_*.bin (74-82), data_*.bin
    SHADERS/ DECALS/ DEBUG/ MODELS/ GARAGE/ MISC/
  UI/SCREENS/ UI/LOCATIONS/SET1, SET2/ UI/PEOPLE/
  AUDIO/                       TXR_XACT.xgs, SB_SYSTEM_SE.*, CAR_SE.xwb, ENGINES/, MUSIC/
BUILD_CRS/
  BUILD_CRS.xml
  COURSES/RACE_MAP/            header_pool0, VARIANT_0-2/ (collision, route, set_1, set_2,
                               AREA_nn/lights, AREA_nn/model_nnn)
  COURSES/PLACE_1/             race modes 8-10's course, the same shape
  COURSES/FRONT_END/SCENE_n/   the front end's scenes
  COURSES/SHADERS/
```

The car sets are named by what loads them: the car scene's model set is 0 for the front end's
stands (the garage and the dealers) and 1 for a race and the parking area, and set a or b follows
it ([game_data.md](game_data.md), "Car models: sets a, b and c"); set c is the cockpit view's.
Part slots are named by kind and variant from the slot tables ("Part slots"): `fb_00`-`fb_12`,
`cool_NN_M`, `rb_`, `ss_`, `rs_`, `bn_`, doors, mirrors, `hl_`, `tl_`, `fender_`, `engine_`,
`muffler_`, and single slots (`cabin`, `meters`, `roll_cage`, `interior`, `gauges`, `seats`,
`steering`, `neon`, `shadow`). Names come from the code and its strings where they're known; ids
nobody has worked out yet go to `GLOBALS/MISC/<id>` (119 of them).

The stock language's text tables (22637-22653, `TEXT/<id>.string`) and fonts (1, 2,
22654-22657, `GLOBALS/FONTS/<id>`) are unpacked too, so the folder is whole; `ADDON_DATA/LANGUAGE`
and the font folders serve over them as before. Not unpacked: the movies (22812-22821), which stay
where the disc has them (loose files there, not in the `.DAT`), and the 15,039 empty part slots (no
data).

Coverage (SBX): 24,368 ids, 9,329 with data; 9,319 in the layout (7,960 in `BUILD`, 1,359 in
`BUILD_CRS`), 98.7% in named folders. About 2.5 GB for `BUILD` and 3.3 GB for `BUILD_CRS`; the
2.6 GB of packed `.DAT`s go once their folder is whole, unless kept ("Removing the packed archives").

## The files

- `LOOSE_LAYOUT.tsv` (shipped beside `TABLES.xml`, from `sbx_pc/data`): id, group, path for each
  id the launcher unpacks. Ids and paths only. Made by `tools/derex/loose_layout.py ship --labels
  <sbxr_tools>/labels/sbx` (the course archive is placed by sbxr's scan labels; everything else by
  the code's layouts).
- `DATA/BUILD/LOOSE.tsv` (and `BUILD_CRS`'s), written by the launcher last: id, path, the stock
  bytes' size and XXH3-64, the file's write time. The engine takes a file whose size and time are
  unchanged as stock without reading it.
- The TOCs, written by the launcher: the master names a TOC per top folder; `CARS`, `TRAFFIC`,
  `WHEELS`, `TIRES` and `COURSES` a TOC per sub-folder (a car, a course place); each lists its files
  as `<File Id Path>` from its own folder. Unpacking again rewrites them.
- `STOCK_HASHES.tsv` (shipped beside `TABLES.xml` once made): the leaderboards' baseline, each
  gameplay archive file's expected hash (BUILD 72-96 and every course file): the disc's and, where
  `PATCH_DATA` has one, SBX's fix. Hashes only. Made for a release with `sbx --write-stock-hashes`
  from an install of SBX. Without it the baseline is `PATCH_DATA`'s files, as before
  ([modding.md](modding.md), "The gameplay fingerprint").

## The launcher

`src/launcher/loose_data.*`, the Home tab's Unpack data / Restore unpacked and the command line
([launcher.md](launcher.md)):

- **Unpack** reads Shutokou Battle X's packed archives (the course archive's `SBX_` copy first, as
  an install with both discs names it; a TOC whose SHA-1 isn't SBX's is refused), unpacks each entry
  with the engine's own decompressor (`game/ucl.cpp`, now in `sbx_install`), writes it at its
  layout path, then the TOCs and `LOOSE.tsv`. No sbxr_tools needed: the mod tools are a separate
  release. The courses only when asked.
- **Verify** checks the install (`install.xml`) and every unpacked file against `LOOSE.tsv`.
- **Restore** unpacks the changed files again from the packed archives, refusing when the archive
  itself isn't stock any more; `--repair` from the disc puts the archives back first, then restores.
- **At install** (the window's set-up and `sbx --install`) the main archive is unpacked by default
  (John, 2026-12-12; `--no-unpack` skips it); the courses stay packed unless asked. Only SBX's archive
  unpacks: another disc's install skips it with a line.

### Removing the packed archives

Once a folder is whole, its archive's `.DAT` goes (John, 2026-12-12), unless "Keep packed archives
as backup" is ticked (`--keep-packed`). `loose::RemovePacked` removes it only when `LOOSE.tsv` lists
every id the archive has data for (the disc's own loose files aside) and every listed file checks
out; it writes `PACKED_REMOVED.txt` in the folder first (the `.DAT`'s path from the content folder).
The `.TOC` stays: it's the engine's index of the ids.

- The engine (`game/archive.cpp`, `DatRemoved`): a `.DAT` that file names and that's gone opens as
  empty, isn't opened for the game's own handle (nor closed at shutdown), and a read of it logs that
  DATA's folder should have served it. With `loose_data` off the game stops with a message (turn it
  on, or repair from the disc).
- The install's check skips a removed `.DAT` (it isn't missing).
- A restore of a folder whose `.DAT` is gone asks for the disc: `sbx --repair <disc>` installs the
  `.DAT` again, restores the changed files and removes it again (unless `--keep-packed`, which keeps
  it and drops `PACKED_REMOVED.txt`); in the window, Set up again from the same disc does the same
  (install, unpack, remove).
- Installing another disc that takes over the main archive's shared group replaces the files as any
  install does; re-unpack after it.

## Tools

`tools/derex/loose_layout.py`:

- `map` / `stats`: the full layout (every id, with type, size and how it was placed) and its
  coverage.
- `ship`: `data/LOOSE_LAYOUT.tsv`.
- `tocs`: the TOCs for a layout under a folder, for laying out a `PATCH_DATA` or package folder by
  hand (an existing TOC keeps its lines; missing ones are added).

## Planned

- **Per-car tables**: a car's XML tables at its folder's root (`CARS/Z33/CarTires.xml`...), its
  rows of the 15 car-keyed tables (`KEYS.xml`: 6 by car, 9 by model block) as a patch scoped to the
  car, merged before the packages'; `GLOBALS/TABLES` for the rest. The car specs (72) need their
  XML form first (`sbxr_tools/layouts/car_specs.toml`).
- **Dropping the packed archives** once a folder is whole: the engine opens both `.DAT`s at start
  (the game's own loader handles, `game/archive.cpp`), so that needs those opens to allow a
  missing archive.
- **The other disc**: its main archive's ids shift after 22558 and 22838 (`docs/itc_differences.md`
  and the BUILD remap), so it needs its own id map; after this layout is settled.
