# Modding plan

A plan for mod support beyond today's file replacement, kept for later
reference. Built so far: the patch loader, languages ("Languages" below),
the texture library and per-language cutscenes (`docs/game_data.md`,
"Texture library" and "Loose files"), custom music
(`assets/ADDON_DATA/CUSTOM_MUSIC/`, `docs/custom_music.md`), which reads its
own folder and needs neither loader, and mod packages with table patches
(milestone 1, `docs/modding.md`: `ADDON_DATA/<package>/MOD.xml`, the mod list,
load order and conflicts, the launcher's Mods tab, `--validate-mods`, the
gameplay fingerprint), and growable tables (milestones 3 and 4: patches add
rows to the per-car and per-block tables, which go to extension blocks in
SBX's content arena while the stock tables stay where they are, and the
native readers go through refs, `src/game/table_refs.h`; `docs/game_data.md`,
"Tables in the executable", and `docs/modding.md`, "Adding rows"), new
files and new text by key (milestone 5: archive ids from 24368 and string
ids from 8192, `src/hooks/new_content.h`; `docs/modding.md`, "New files" and
"New text"), and the car registry (milestone 6, `docs/modding.md`, "Adding
a car"). The other registries and the rest of this plan aren't built.
Function names and data formats are in
`docs/functions.md` and `docs/game_data.md`.

## Two loaders

Replacing something that exists and adding something new are different
problems, so they get separate loaders on a shared base.

**Patch loader** (`src/hooks/patch_loader.cpp`, `assets/PATCH_DATA/`,
built): replaces existing archive ids with loose files. It doesn't need to
know what the files mean, and works for anything from one file to the
whole Restored patch, through the game's own loose-file support. The
folders, the TOCs and how it works are in `docs/game_data.md`, "Patch
data".

**Addon loader** (`assets/ADDON_DATA/`): new content loaded beside the
base game, like DLC. Two layers:

1. **Archive layer** (built). Each package's new files get ids above
   `BUILD_CRS` (24,368 and up) by key, in a third TOC SBX makes at
   `Archive::Init`; the native `Archive::Load`, `GetToc` and `GetSize` take
   the range (`game::ArchiveEntry`) and the overlay serves the files. New
   text gets string ids past the stock strings the same way. The XEX's
   archive counts and the `.TOC` files don't change.
2. **Registries.** New ids do nothing until the game asks for them. A
   new car only shows up if the car table, the shop lists, the name
   strings and the model lookup all know about it. Each kind of content
   (cars first; wheels and paints later) gets its own registry, filled
   from the addon's manifest.

Both share one overlay layer that serves archive entries from loose files
(built: `src/hooks/overlay.cpp`, its inputs an ordered list of layers,
`PATCH_DATA` then each mod package; the folder scan is
`src/launcher/overlay_files.cpp`, shared with the launcher), with their own
on/off setting each (`patches`, `mods`). The packages are
`src/hooks/packages.cpp` over `src/launcher/mods.cpp` (shared with the
launcher), the new files and text `src/hooks/new_content.cpp` (ids from
`launcher::mods::AssignNewContent`), the languages
`src/hooks/languages.cpp`; `patch_loader.cpp` puts them together at
`Archive::Init`.

**Table patches**: the executable's tables (car tables, gauges, course
table, menu lists; one page per area in `docs/tables/`) change through
their dumped files. A mod ships only what it changes, `TABLES/<Name>.xml`
with `Mode="patch"` (`src/launcher/table_dump.h`, "Patches"), applied
over the player's stock dump; `sbx --diff-tables <edited folder> --out
<package>/TABLES` writes them from edited copies of the dumps
(`docs/game_data.md`, "Tables in the executable").

## Design rules

- **Addons name their content; the loader assigns ids.** Ids are given
  out at load, so two addons can't both claim car 72 or the same archive
  id, and any set of addons can be installed together.
- **Load order: base game, `PATCH_DATA`, mod packages** (built,
  `docs/modding.md`): packages replace and add (textures), in the player's
  mod list order, later wins, conflicts listed. New content (virtual ids)
  will come through the same packages.
- **Addon state goes in a sidecar save**, keyed by addon name: owned
  addon cars, their unlocks, anything that doesn't fit the 129,200-byte
  save. The stock save stays untouched and compatible with the original
  game and Import Tuner Challenge. A save that references a missing addon
  must still load (skip the car, or fall back to a stock one).
- **Folder layout:** patches in `assets/PATCH_DATA/`, laid out like the
  game's files (`PATCH_DATA/BUILD/TXR/BUILD/`); languages in
  `assets/ADDON_DATA/LANGUAGE/` (below); addons in
  `assets/ADDON_DATA/<name>/`.

## Example: more cars

The car spec loader isn't the limit: `sub_820CBFE8` works out the car
count from the entry's size (size / 8,432, stored at params+56), so a
bigger `00000072.bin` loads through the patch loader. The limits are in
the code that uses car ids:

| Limit | Where | What breaks |
|---|---|---|
| 72 cars | About 15 functions compare against 72, including the starter/shop list builders (`sub_8217F2A0`, `sub_82272370`, `sub_8224A0E8`); not all of them are about cars. | Cars past 72 are never listed. |
| 96 cars | The save's car unlock bits are three words at `0x1985C`, bit n of the first word for car id n (`docs/game_data.md`, "Saves"). | Ids 72-95 fit; 96 and up need more save space. |
| 23 road cars | `Params::GetCarParts` indexes the aero tables (74-82) by car id; they hold 23 records. | A new road car (car list 0) reads past the tables. |
| 45 models | Car models are fixed id runs in `BUILD` (45 cars x 226/197/55 ids). | New models need new archive ids. |
| Names, pictures, sounds | String table 22637, the menu XMDs, the engine sound byte. | Each needs an entry for the new car; how the game finds them isn't traced yet. |

In stages:

1. **Reuse empty slots (no code).** 11 unused BOSS slots (12-19, 21-23)
   and the 4 cut cars already have records, lists and unlock bits. A mod
   edits a record with `sbxr_tools/car_specs.py` and ships it through the
   patch loader. Only 45 cars have models, and the unused BOSS slots
   aren't among them, so a slot borrows or replaces an existing model
   (once the car id to model mapping is known).
2. **Car registry in the addon loader.** A mod car is a folder, e.g.
   `ADDON_DATA/<name>/CARS/<car>/`, with a manifest (TOML or JSON),
   its spec record, models, textures and name strings. The port gives it
   an id from 72 up and serves it through hooks:
   - **Specs:** extend the table in memory after load.
   - **Lists and counts:** patch or hook the comparisons against 72 that
     mean "car count".
   - **Parts:** hook `Params::GetCarParts` so a mod car gets aero records
     from its folder, or a stock car's.
   - **Archive ids:** the virtual id range above.
   - **Save:** the sidecar save.

## Example: car parts

Parts are spread over code and data: the levels in the car's tuning
(car +1740 to +1780, kept in the save as values), their stats (tables
74-82, by car id), the parts record words that pick a model variant, the
model slots (fixed id runs per car: 226 in set a, 197 in set b, 55 in set
c), the body kit and aero set tables (`0x82009318`, `0x82009990`, blocks
0-17 only) and the tuning shop's option counts (not traced yet).
`docs/game_data.md`, "Parts record words, body kits and the cut cars".

The plan is a native parts catalog, per car (the game shares no parts
between cars; wheels are the only generic ones):

- `ADDON_DATA/CARS/_STOCK/` exported from the game's tables and model
  slots (only variants that exist), overrides in
  `ADDON_DATA/CARS/<CAR>/PARTS.xml`: kind, level, name string, price,
  stats, model files by path (virtual ids from the addon loader).
- The stats (`Params::GetCarParts`), the model loads (sets a, b, c) and
  the body kits ask the catalog. The saves keep their level words; a
  level whose mod part is missing falls back to stock.
- With tier 3 (the tuning shop is menu code): option counts, names and
  prices from the catalog, and a set-a loader that loads only the picked
  parts (more than 13 variants a kind, shorter garage loads).

Until the addon loader exists, a new variant can fill an empty slot
through `PATCH_DATA`; e.g. the ECLI's front bumper 1 is set-a asset 5188
and set-b asset 14807. With `--unlock_cut_cars` it shows as soon as the
set-a file is there; the menu has to offer the level.

## Languages

Built and working (phase 1 of the language plan: a language chosen at
start-up). `src/hooks/patch_loader.cpp` serves a language's files through
the same overlay as `PATCH_DATA`:

```
assets/ADDON_DATA/
  ADDON.xml                     the master TOC: the languages and font scripts
  LANGUAGE/
    EN/
      EN.xml                    its TOC: texture redraws (TEXTURES/...)
      00022637.bin ...          string tables and localized bitmaps, by archive id
    JP/                         no files: the disc's
    FONTS/
      DEFAULT/                  the fonts every language shares
        SDF/TYPEFACE/00022654.dat ... distance-field font containers, by archive id
        SDF/HEADERS/            SBX's own menu headers (not archive ids; not scanned)
        SD/TYPEFACE/00022656.dat      the 720p fallback
      <SCRIPT>/                 a script DEFAULT can't show (HANGUL...), same layout
```

- `ADDON_DATA/ADDON.xml` says which languages and font scripts there are;
  no folder is searched for. Paths are from ADDON_DATA:

  ```xml
  <TOC>
    <Language Code="EN" Name="English" Path="LANGUAGE/EN">
      <Toc Path="LANGUAGE/EN/EN.xml"/>
    </Language>
    <Language Code="JP" Name="Japanese"/>          no Path: the disc's
    <Font Script="DEFAULT" Path="LANGUAGE/FONTS/DEFAULT"/>
  </TOC>
  ```

  A `<Language>` can name its font script (`Font="HANGUL"`, else DEFAULT);
  a `<Language>` or `<Font>` names the TOCs of its texture redraws. Without
  `ADDON.xml`, languages are off (logged).
- `--language` (a `Code`; empty: EN if `ADDON.xml` has it, else JP) picks
  the language. The languages are read once, at `Archive::Init`, so a
  change applies at the next start; F4 lists the languages `ADDON.xml`
  names.
  There is no font quality setting: SDF is the standard, SD the fallback.
- Generic UI art isn't per language: it's a patch,
  `PATCH_DATA/BUILD/TXR/BUILD/UI/` (named by `BUILD.xml`'s
  `<Toc Path="UI/UI.xml"/>`): redrawn raster bitmaps in `UI/TEXTURES/`,
  single-color elements as distance fields in `UI/SDF/`.
- Every id found in any language or font folder is a language id. For those
  ids a `PATCH_DATA` file is ignored (logged), so English text left in
  `PATCH_DATA` can't show in Japanese; the chosen language's file is served,
  else the disc's.
- A font id is looked for in `FONTS/<script>/SDF/TYPEFACE/`, then
  `FONTS/DEFAULT/SDF/TYPEFACE/`, then the same two with `SD`, then the
  disc's. The script is the `<Language>`'s `Font`, else DEFAULT.
- Files in a language folder are flat and named by archive id: 0-23008 are
  BUILD ids, 23009-24367 BUILD_CRS ids.
- A language folder without archive files changes nothing: the disc's
  (or `PATCH_DATA`'s) files are served. The repo's `LANGUAGE/EN/` holds the
  Restored patch's text tables (22637-22653) and localized menu screens.

Switching while the game runs and live reload (phases 2-4) aren't built.

## What has to be traced first

- How a car id leads to its model block, name string, menu picture and
  engine sound.
- Which of the comparisons against 72 mean the car count.
- How a garage save slot (1,964 bytes) stores its car and tuning.

Logging hooks are the way in: hook the getters (`Params::GetCarSpec`,
`Car::Refresh`, `Archive::Load`), log every car id and archive id that
goes through them, and play through the menus and a race.

## Order of work

1. Done (milestone 1): the overlay, packages and languages split out of
   `patch_loader.cpp`, two settings, mod packages with table patches.
2. Done (milestone 5): the addon archive layer, new files and new text by
   key (`docs/modding.md`, "New files" and "New text").
3. The tracing above.
4. Done (milestones 3 and 4): growable tables. Rows past the stock ones go
   to extension blocks (no relocation: the stock tables keep their
   addresses), the readers of the per-car and per-block tables read through
   refs, and `IsCarId`, `CarModelBlock`, `ModelBlockCount` and
   `CarPictureFrame` (`garage_stage.h`) are the central checks the registry
   will extend.
5. Done (milestone 6): the car registry: ids for new cars (by key), their
   rows in the growable tables, the list loops, their names and model files
   by key (else the base car's), the sidecar save, replays and online
   (`docs/car_ids.md`, "Status"; `docs/modding.md`, "Adding a car").
