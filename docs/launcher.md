# Launcher and installer

SBX PC ships no game content. The launcher installs it from the player's own disc image, then starts the engine.
Code: `sbx_pc/src/launcher/` (no renderer); build: `sbx_pc/cmake/launcher.cmake`. With no arguments
`sbx.exe` opens its window (SDL3 and Dear ImGui; see "The window"); with arguments it's the command line below.

The launcher is an engine loader: it finds game folders, each with a `game.xml`, and starts the engine a folder
names. A fork of the game, or an engine that only patches ours, ships its own folder next to ours and can share
another folder's content.

## Layout

```
<root>/sbx.exe                    the launcher (target sbx)
<root>/LAUNCHER/LANGUAGE/<CODE>.xml  the launcher's text, one file per language (shipped; see "Languages")
<root>/portable                   optional: launcher.toml and the saves beside the launcher (see "Profiles")
<root>/SBX/game.xml               the game folder's manifest
<root>/SBX/sbx_pc.exe             the engine
<root>/SBX/sbx.toml               the PC's settings, edited by the launcher and the engine
<root>/SBX/install.xml            what the installer copied, with hashes
<root>/SBX/engine_info.xml        the engine's --engine-info, cached by the launcher
<root>/SBX/TABLES.xml              the table schema the engine reads (shipped; addresses only)
<root>/SBX/itc_corrections/       shipped: itc.xml, the deltas that make SBX's tables from ITC's executable
<root>/SBX/KEYS.xml               shipped: labels for stock ids (car ids, model blocks, courses) the table dumps show
<root>/SBX/ASSETS/...             the content
<root>/SBX/ASSETS/IMAGE/SBX.image  SBX's image data, made from the disc's executable at install
<root>/SBX/ASSETS/IMAGE/ITC.image  or, from Import Tuner Challenge without its install table, ITC's own
<root>/SBX/ASSETS/TABLES/SBX/     the tables, dumped from that image
<root>/SBX/ASSETS/ACHIEVEMENTS/SBX|ITC/  achievements.xml, title.png and each achievement's picture
<root>/SBX/ASSETS/REMAP/          shipped: itc_build_map.xml (ITC's main archive read with SBX's ids),
                                  itc_image_map.tsv (ITC's executable to SBX's image data)
```

`game.xml`:

```xml
<Game Id="sbx" Name="Shutokou Battle X" Engine="sbx_pc.exe" Content="ASSETS" Schema="1">
  <Disc Id="sbx"/>
  <Disc Id="itc"/>
</Game>
```

`Content` is relative to the game folder; a patch engine points it at another folder's content (`..\SBX\ASSETS`).
`Disc` lists the discs that can install the game (any one is enough). `Schema` is the layout of the content and the
tables the engine reads.

## What is installed

Only what the game opens:

| On the disc | In ASSETS | |
|---|---|---|
| `DATA/BUILD/TXR/BUILD.DAT`, `.TOC` | same path | one copy: Shutokou Battle X's if installed, else Import Tuner Challenge's |
| `DATA/BUILD/TXR/BUILD_CRS.DAT`, `.TOC` | `SBX_BUILD_CRS.*`, `ITC_BUILD_CRS.*` | one per disc: the courses can be switched |
| `DATA/TXR/MOVIE/*.wmv` | `SBX_*.wmv`, `ITC_*.wmv` | one per disc |
| `DATA/AUDIO/*` | same paths | one copy, like BUILD |
| `DATA/DEBUG/DEBFONT.XPR` | same path | one copy (the loose-file table names it) |

Not installed: `default.xex` (what it gives is written out instead: see below), `DATA/FONT` and `DATA/SHADERS` (not
used: the fonts are in BUILD and the shaders are ours), the rest of `DATA/DEBUG`, `$SystemUpdate`.

The engine reads the per-disc files under the course source's prefix and falls back to the plain names, so a
developer tree with the disc's own names still runs. With only ITC's main archive installed, the engine reads its
TOC in SBX's order through `REMAP\itc_build_map.xml`.

Files kept once are replaced together when a disc that comes first is installed later (Shutokou Battle X before
Import Tuner Challenge); a file only the replaced disc had is removed.

## Identifying a disc

A source is a disc image (a full dump or a trimmed XISO) or a folder the disc was extracted to. The installer reads
`default.xex`'s header (title id, media id, and the image digest, which a decrypted copy keeps) and matches it against
`known_builds.cpp`, then checks the SHA-256 of both TOCs. Anything else is refused with the name of the file that
didn't match.

| | title id | media id | image digest |
|---|---|---|---|
| Shutokou Battle X (Japan) | 474507D1 | 14DA48DA | `67d122fc783a4e2e93332ec01994d12abb0cc97b` |
| Import Tuner Challenge (North America and Europe: one disc) | 555307EE | 1E9F4315 | `291ca38d21bd2a700ec9ad5908f1697ee3a4a1fc` |

## Sources

Any legit copy of the files works, since identifying and checking go by the files inside:

- a full Redump dump (the game partition at XGD1, XGD2, XGD2-hybrid or XGD3's offset) or an XISO (lossless,
  trimmed, wiped or rebuilt by extract-xiso);
- a ZArchive (`.zar`, zstd blocks; recognized by its footer);
- a folder the disc was extracted to;
- an XboxKit `.hash` list (`<sha1> <path>` per line): the files it names, from the folder it sits in.

Formats from XboxKit (github.com/Deterous/XboxKit, MIT) and ZArchive (github.com/Exzap/ZArchive, MIT No
Attribution), read with our own code; zstd (BSD) decodes `.zar` blocks.

## What the executable gives

The executable (`default.xex`) is loaded at install (AES-128 and LZX, adapted from the SDK's loader; LZX by
libmspack, LGPL 2.1) and dropped afterwards. From it:

- the achievements (its XDBF resource): `achievements.xml` with every language's texts, `title.png` and the
  pictures; each disc's own. The engine's window takes `title.png` as its icon (SBX's first);
  `sbx_pc` carries no icon of its own, since nothing from the disc goes into the repository. The texts in
  more languages come with the language pack instead (`ADDON_DATA/LANGUAGE/ACHIEVEMENTS.xml`, the same form:
  English from the other disc's published texts, Japanese from SBX's, and a `<Secret>` text for hidden
  ones), so an SBX-only install shows them in English; the engine (`system/achievements.cpp`) and the
  launcher's Achievements window (Home's profile area; `achievements_page.cpp`: pictures, texts, points, the profile's unlocks and
  their dates; hidden ones shown as secret until unlocked) take the pack's text in the game's language
  first, then the disc's;
- the image map, `IMAGE/SBX.image` (`image_map.h` has the format): Shutokou Battle X's image data as the engine
  maps it: `.rdata` from the image base (the header page with it), `.data` and `.XEXID`, the import records, the
  entry point, the stack size and the header fields the game reads. Not the code, and not `.idata`/`.XBLD`: the
  loader puts the title's resource over them and nothing reads it from memory;
- the tables `TABLES.xml` names, dumped from the image map at SBX's addresses into `TABLES/SBX`, each as its own
  XML file: one `<Row>` per entry with its fields' values (or `<Bytes>` lines, hex, for a raw table). The engine
  writes them into the image at start-up, so edited files change the game. The schema is
  `sbx_pc/data/TABLES.xml` (addresses and layouts only); the tables and the format: `docs/game_data.md`, "Tables in
  the executable".

The tables are SBX's whichever disc they come from, so a player with either disc runs the same data. They're kept
once (group `image`) with the image map, from the disc that comes first, like BUILD.

## Installing from Import Tuner Challenge

Two ways, by what ships with the engine. Without the install table below (tables mode, `sbx_image_source =
tables`): the launcher keeps ITC's own image data (`IMAGE/ITC.image`, ITC's layout) and dumps SBX's table files from
it through each table's `<Build Id="itc">` in `TABLES.xml` (where its bytes are in ITC's image, and corrections:
addresses, archive id shifts, and deltas for the data that differs, from `itc_corrections/itc.xml`;
`docs/game_data.md`, "Import Tuner Challenge"; what differs: `docs/itc_differences.md`). All 3,329 tables come out,
each SBX's file byte for byte. Every table must: when TABLES.xml has a table with no itc build, or the corrections
file is missing, the install refuses, naming them ("can't install the tables from Import Tuner Challenge
(sbx_image_source = tables): 154 tables can't be made ..."). `--dump-tables` then dumps from `ITC.image` the same
way.

With the install table:

ITC's executable holds the same game data in another layout, some of it with other values. The install table
`REMAP/itc_image_map.tsv` (shipped; `image_translation.h` has the rows) builds SBX's image data from it, byte for
byte: ITC's bytes copied to SBX's addresses, ITC's code and data addresses and archive ids translated (the two
games' function map, the copied runs, the archive id ranges), SBX's own addresses where ITC's word has no
translation, and a correction per item where ITC's value differs (ITC's item plus a delta). Bytes with no
counterpart in ITC at all are carried as SBX's values (`carry` rows: 4,253 bytes, nearly all SDK library data no
code reads; the tool lists them). The table holds no other bytes of SBX's.

`tools/xex_tables/itc_install_table.py` writes it from both images and `image_compare.py`'s translation, and
checks it by building the image the launcher's way. ITC's main archive is read in SBX's order through
`itc_build_map.xml`. Its course archive (`BUILD_CRS`) is in SBX's order as far as the two executables' id tables
show (not yet checked against the two TOCs), its ids two higher (they follow BUILD's two extra entries): the
table's last id range covers them, and the engine reads ITC's course archive with SBX's ids as it is.

Every copied file is also checked against the disc's file list (SHA-1, `known_files.cpp`, generated from the
`.hash` lists by `tools/launcher/hash_lists.py`): a damaged or modified source file is refused by name.

## Starting the engine

The launcher starts `game.xml`'s engine with `--game-root=<folder>`, `--assets=<folder>\ASSETS`, `--profile=<the
profile's folder>`, `--mod-list=<the engine's folder>\mods.xml` (the Mods tab's list, below), a
`--content=<folder>\PATCH_DATA` / `ADDON_DATA` for each of those folders the game folder has, and when two
discs are installed `--course-source=sbx|itc` (whose course archive and movies to use). A `--content` folder named
PATCH_DATA or ADDON_DATA is used in place of the one inside the assets (the patch loader, custom music, the
movies, and `game:\PATCH_DATA\...` / `game:\ADDON_DATA\...` opens); without one the
engine reads them from the assets as before. The engine also takes `--settings` and `--engine-info=<file>` (`-` for
standard output: writes its name, version, schema versions and every setting with its type, default, F4 group and
subgroup, label, description, restart, scope, slider range and choices as XML, then exits; `base/launch.h`). With no
options the engine runs as before (`assets` next to it).

## install.xml

The installed discs (`<Source Id="sbx"/>`, no path: where a disc was installed from isn't kept; an older file's `From`
is read and dropped), and every copied file with its size, XXH3-128 hash, the disc it came from, and its group for
files kept once. Files are copied to `<name>.part` and moved into place; `install.xml` is rewritten after each file,
so a stopped install knows what it finished. Verify rehashes every listed file; repair copies only the files that
failed, from a disc that supplied them. The window shows each installed disc as "SBX installed" / "ITC installed".

## Uninstalling a disc

The same way install works, per disc (`PlanUninstall` and `Uninstall` in `install.h`):

- the disc's own files go (its prefixed course archive and movies, its achievements);
- the shared files (groups `build`, `audio`, `image`, ...) come from the installed disc with the lowest priority (SBX
  0, ITC 1). When the disc being removed isn't their supplier they stay. When it is and no other disc is installed,
  they go too. When it is and another disc is installed, they're copied from that disc first (its disc image or
  folder is needed: the launcher asks for it, `--uninstall sbx --from <ITC disc>` on the command line, without it the
  uninstall is refused and says which disc it needs), then the old ones go, so the install keeps working. A stopped
  or failed copy lists the old files again and leaves the disc installed;
- folders left empty go; shipped files (`REMAP`, `TABLES.xml`, `KEYS.xml`, `itc_corrections`, `game.xml`) stay; `install.xml` is
  updated.

## Profiles

The player picks one save location; each profile is a folder in it with the player's own things: their settings,
saves and achievements. Code: `src/launcher/profiles.*` (the launcher), `src/base/paths.*` (the engine).

```
<save location>/<name>/sbx.toml        the profile's settings: only the per-profile ones it changed
<save location>/<name>/saves/          its saves (the engine's content root: <profile id>/<title>/<type>/...)
<save location>/<name>/achievements/   its unlocks (474507D1.toml)
<save location>/<name>/.in_use         the engine's process id while it runs with the profile
<data>/launcher.toml                   profile = "<name>" (the one in use), save_location = "<folder>"
```

`<data>` is `%APPDATA%\SBX PC` on Windows and `$XDG_DATA_HOME/SBX PC` (else `~/.local/share/SBX PC`) on Linux; with a
file named `portable` beside `sbx.exe` it's the launcher's folder. The save location is per PC (`launcher.toml`).
By default it's the engine's own save folder ("Shutokou Battle X" in Documents on Windows, in `$XDG_DATA_HOME` or
`~/.local/share` on Linux), so saves already there are found; portable, `Saves` beside `sbx.exe`. A location inside
the data folder is stored relative to it. A profile is a folder there with an `sbx.toml` or `saves/`; a profile name
is a folder name (at most 64 bytes, none of `<>:"/\|?*`, no leading or trailing space or trailing dot) and not one
the engine writes there (16 hex digits, `achievements`).

The launcher makes, renames, copies (everything: settings, saves, achievements) and deletes (the whole folder)
profiles in the save location (Home's profile list, with each profile's unlocked achievement count) and starts the engine
with `--profile=<folder>`. The engine then reads the profile's `sbx.toml` over the PC's (the per-profile settings
only; a PC setting found there is logged and ignored), F4's Save writes the per-profile settings changed there and
the rest to the PC's, the saves go to `<profile>/saves` (the files layer's content root) and the unlocks to
`<profile>/achievements/`. Unlocks found under `saves/achievements/` (written by older builds) or an older build's
`assets/achievements/` are merged in.

**Changing the save location** (Home's Save location row: Open, Change, Default): the launcher offers to move the profiles
there. It moves them only when the new location has no folder with a profile's name; never overwrites. Each profile
is renamed where it can be (the same drive), else copied, and the copies' sources are deleted only after every
profile is there and each copy matches its source byte for byte. On a failure the renames are undone and the copies
removed, so the old location is as it was and stays in use. "Don't move" uses the new location as it is. Turning
Portable on or off changes where `launcher.toml` is, so the default location changes too: the same question is
asked (Cancel keeps the profiles where they are), except when Portable is turned on (below).

**Portable saves:** when Portable is turned on, or the launcher starts portable with no profile in its save location
yet, and the save location in use before (on a first start, the engine's own save folder) has profiles or saves
without a profile, the launcher asks whether to copy them there ("Copy") or leave them. Portable is often a second
copy (a USB drive), so they're copied, each copy is checked byte for byte against its source, and the originals stay.
Nothing is overwritten: a profile whose name is there already is skipped and listed. The saves without a profile
(the profile id folders and `achievements/`) become the profile `Default`, unless that name is taken (then skipped
too). A copy that fails or differs is removed and the copying stops (the copies made before it stay). A copied
profile's `.in_use` isn't copied. Code: `profiles::PlanImport`, `ImportSaves`.

**Profiles in use:** with `--profile` the engine writes `<profile>/.in_use` (its process id) at start and removes it
when it closes (`base/paths.h`, `MarkProfileInUse`); a file left by a crash names a process that's gone and counts
as free. The launcher reads these files once a second and also counts the engines it started. While the game runs
with a profile, Rename and Delete are grayed out for it (tooltip "The game is running with this profile."); while
the game runs at all, Change, Default, the save location dialog's Move and Use, and Portable are. `profiles::Rename`,
`Delete` and `MoveProfiles` refuse a profile in use too. New and Copy stay available (a copy has no `.in_use`).

Without `--profile` (`run.bat`, `run.sh`, an old launcher) everything is as before: `SBX/sbx.toml` holds every
setting, and the saves and unlocks are at the top of the engine's own save folder.

**First start:** with no profile in the save location, the launcher makes `Default` and moves what the engine wrote
there without a profile into it: each profile id folder (16 hex digits, such as `B13EBABEBABEBABE`, and
`0000000000000000` for shared content) into `Default/saves/`, and `achievements/` into `Default/achievements/`.
These are renames in one folder tree, each logged. Anything else there is left alone; nothing is deleted. If a move
fails, the moves made are undone, no profile is made, the error shows in the log and on Home, and Play runs
the engine without a profile (the saves where they were); the next start tries again. Once a profile exists, saves
`run.bat` writes later at the top of the folder stay there.

**Settings split** (`src/base/settings_scope.h`, the one place that decides; by F4 tab and group, with a few
per-setting exceptions; `--engine-info` gives each setting's `Scope`). The PC's `SBX/sbx.toml` holds every setting and
is the default a profile's value overrides:

| Kept in the profile (player preferences) | Kept on the PC (`SBX/sbx.toml`) |
|---|---|
| Game: Title, Cars, Saves, Audio (music, mute), Achievements (pop-ups) | Graphics (all but the three on the left), Game: Language, Patches, `audio_maxqframes`; Input: `hid_mappings_file` |
| `camera_fov`, `subtick_input`, `subtick_input_sensitivity` | Online: `online_backend`, `online_socket_fixes`, LAN; Game: `storage_backend` |
| Online: General (`online_region`, Home's Region list; the name online is the profile's name) | Overrides, Logging, Renderer |
| Input (controls, mouse, key binds) | |

## The window

The launcher's icon is `src/resources/app.ico`: the program's resource on Windows (`app.rc`) and the window's
icon on every system (its 256 x 256 PNG, embedded as `launcher/generated_launcher_icon.h`).

Tabs: **Home** (the game folders on the left; the selected one on the right with its installed discs, each with an
Uninstall button and a confirm, File.../Folder... to install, Verify (the unpacked files too),
Unpack data with "With the courses" and "Keep packed archives as backup" (off: the unpacked archives' `.DAT` goes;
set-up unpacks the main archive the same way) and Restore unpacked (`--unpack-data`, `--restore-data`, below); under them the Language list (see "Languages"), the profile area and Play), the
**settings tabs** (all but Online) and **Mods**; a log and progress bar below every tab.

Tables TABLES.xml adds after a disc was set up are made from the installed image map when needed: at Verify
and at Play (`--dump-tables` does the same from the command line). The course source is the install's own
(`--course-source` on the command line), or Import Tuner Challenge's map with the game's `itc_map` setting
(Game > ITC); Home has no course list.

**Mods** lists the mod packages in the selected game's `ADDON_DATA` (the game folder's, else the one in its content):
a checkbox each, Up and Down for the load order (later wins), name, version, author and state (its place in the load
order and its conflicts, or why it doesn't load), and the selected one's description, errors and notes. Each change
is written to `mods.xml` beside the PC's `sbx.toml` at once and the packages are checked again (`mods::Load`, the
engine's checks: manifests, Requires/After/Conflicts, table patches against `TABLES.xml` and the dumped tables);
Rescan reads the folder again, Open folder opens it. Changes apply at the next start. Format and rules:
`docs/modding.md`, `src/launcher/mods.h`.

The settings tabs are F4's (same tabs, groups, subgroups, order, labels and widgets: checkboxes, combos with F4's
choices, the render scale slider, the display and language lists), built from the engine's info, not by linking the
engine: the launcher runs `sbx_pc --engine-info=<file>` once per engine build, caching the XML in
`SBX/engine_info.xml` keyed by the engine's size and time. A change is written at once, to the PC's `sbx.toml` or the
selected profile's by the split above (`settings_files.*`, the engine's file format and rules). Each row's "Kept in"
column says which: "PC", "Profile (PC's)" (the profile uses the PC's value; a change goes to the profile) or
"Profile" with a Reset button that takes the value out of the profile's file. Right-click a row for "Use this PC's
value" and "Reset to default". Restart-only settings are marked "(restart)" as in F4.

**Home's profile area**, under the Language list: the Profile list (each profile with its unlocked achievement
count), New, Rename, Copy, Delete and Achievements; the Region list (the profile's `online_region`, the flag
shown online with its name); the Save location row (Open, Change, Default and Portable, the path under it).
There's no Profiles or Online tab: the F4 Online tab's other settings (back-end, LAN) are only in the game's F4
menu. Achievements (no profile or no game folder: off) opens the
selected profile's achievements for the selected game: pictures, texts, points, the unlock dates, hidden ones as
secret until unlocked, in the game's language.

## Languages

The launcher's text goes through `src/launcher/text.*`: each string in the code is its English text, the key, and
`<root>/LAUNCHER/LANGUAGE/<CODE>.xml` gives each key's text in that language (`EN.xml`, `JP.xml` for now; JP is
machine-written and needs a review). A key a file lacks shows the English, and a text whose placeholders (`%s`,
`%zu`, `{}`) differ from its key's is dropped for the key. `EN.xml` lists every key: copy it to add a language.
The source is `sbx_pc/data/LAUNCHER/`: the build copies it beside `sbx.exe` (`cmake/launcher.cmake`), and
`build.bat` and `build_release.py` put it at the install's and the release's root.

The language is the game's `language` setting (F4's Game > Language), a PC setting: one for every profile, kept
in the PC's `SBX/sbx.toml` (a profile's own `language`, from an older version, is ignored with a warning in the
log). Home's Language list sets it as the settings tab's row does (the same value and file; the row shows the
change), the launcher's text follows at once, the game at its next start. Its choices are the row's: Automatic,
ADDON_DATA's languages and the disc's JP. Automatic, the default, is the system's language: JP when the user's
UI language is Japanese (Windows: `GetUserDefaultUILanguage`; elsewhere `LC_ALL`, `LC_MESSAGES` or `LANG`
starting with `ja`), else EN if the game has it, else JP; the launcher's text follows the same rule
(`src/base/system_language.h`). A language with no launcher file shows English. Until the settings tabs are
there (no engine info yet) the list still saves to the selected game's PC file; with no game folder it changes
only the launcher's text for this run.

Not translated: the setting labels and help from the engine (they pass through the lookup, so a file may add them),
messages from the install and profile code (errors, the per-file log lines), disc and game names.

Japanese needs a system font: the launcher merges the first one it finds into its own (Windows: Yu Gothic, Meiryo,
MS Gothic; Linux: Noto Sans CJK, Droid Sans Fallback), as the engine's overlay does. None ships with the launcher.

## Command line

```
sbx --identify <disc image or folder>
sbx --install  <disc image or folder> [--game <folder>] [--no-unpack] [--keep-packed]
sbx --verify   [--game <folder>]
sbx --repair   <disc image or folder> [--game <folder>] [--keep-packed]
sbx --dump-tables [--game <folder>]
sbx --diff-tables <edited folder> --out <folder> [--game <folder>]
sbx --validate-mods [--game <folder>] [--mod-list <file>] [--all]
sbx --uninstall <sbx|itc> [--from <disc image or folder>] [--game <folder>]
sbx --write-expected <file> [--game <folder>]
sbx --expect   <file> [--game <folder>]
sbx --dump-image <disc image, folder or default.xex> --out <folder>
sbx --unpack-data [--courses] [--keep-packed] [--game <folder>]
sbx --restore-data [--game <folder>]
sbx --write-stock-hashes <file> [--from <PATCH_DATA folder>] [--game <folder>]
```

The game folder defaults to `SBX` next to the launcher.

`--unpack-data` writes the installed game data as loose files ([loose_layout.md](loose_layout.md),
`src/launcher/loose_data.h`): Shutokou Battle X's main archive into `ASSETS/DATA/BUILD` (about 2.5 GB), with
`--courses` its course archive into `ASSETS/DATA/BUILD_CRS` too (3.3 GB more), at the paths the game folder's
`LOOSE_LAYOUT.tsv` gives, with the TOCs the engine reads and `LOOSE.tsv` (each file's stock size, hash and write
time). The engine reads every id the loose folders lack from the packed archives; once a folder is whole and
checks out, its archive's `.DAT` is removed unless `--keep-packed` (loose_layout.md, "Removing the packed
archives"). `--install` unpacks the main archive the same way unless `--no-unpack` (`--keep-packed` keeps its
`.DAT`). Only SBX's archives unpack for now (the other disc's ids differ). `--verify` checks the unpacked files too
(a removed `.DAT` isn't missing); `--restore-data` unpacks the changed ones again from the packed archives (which
`--repair` puts back from the disc first, then restores; a removed `.DAT` comes back for it and goes again unless
`--keep-packed`).
`--write-stock-hashes` is for a release: `STOCK_HASHES.tsv`, each gameplay archive file's expected hash (the
disc's, and SBX's fix where the PATCH_DATA folder, by default the game folder's, has one), shipped beside
`TABLES.xml` as the leaderboards' baseline (`docs/modding.md`, "The gameplay fingerprint").

`--dump-image` is for the tools (`tools/xex_tables`, `docs/game_data.md`, "Import Tuner Challenge"): a known build's
executable loaded as the console did, written as `<id>.flat` (the whole image from 0x82000000) and `<PREFIX>.image`
(its image map in its own layout). Nothing of it goes into an install.

`--validate-mods` checks the game folder's mod packages as the engine would load them with its `mods.xml` (or
`--mod-list`; `--all`: every package enabled) and prints the load order, each package's errors and notes, the
conflicts, each package's new files and text with the ids they get, and warnings for files that shouldn't be shipped (the disc's own files, files the install has, whole
dumped tables, language ids); exit 1 when a package has an error (`docs/modding.md`, "Checking a package").

`--dump-tables` dumps the tables again from the installed image map (`SBX.image`, else `ITC.image` through the itc
builds) with the game folder's `TABLES.xml`, no disc needed: an install made before a table was in the schema gets it this way (verify lists such tables as "not
dumped"; repair dumps them first). A table file that differs from what `install.xml` recorded (edited) is kept;
delete it to get the original back. The written files are listed in `install.xml` with the image map's disc. Verify
reports an edited table as changed, and repair from a disc puts the original back.

`--diff-tables` writes a mod's table patches (`<package>/TABLES`): each `<Name>.xml` in the edited folder (copies
of the dumps a modder changed; a file that isn't a table's is skipped) compared with the stock dump, made again from
the installed image map (so edits to `ASSETS/TABLES/SBX` themselves don't count), and `<out>/<Name>.xml` written with
only the changed rows and fields (by index, or by key when the table has a key field), constants, strings or bytes;
an unchanged table gets no file. The format: `src/launcher/table_dump.h`, "Patches". KEYS.xml's labels are written
as comments after the rows they name, in the patches and the dumps.

## Tests

- `sbx_launcher_tests` (`ctest`): makes its own small disc images; no game data needed. Also covers uninstall
  (one disc; both discs, removing the one that doesn't supply the shared files and the one that does, refused
  without or with the wrong replacement disc), `install.xml` without paths (and an old one with them), profiles
  (user data folder, portable, the save location setting, create, copy, rename, delete, achievement counts), the
  first start (the engine's saves and unlocks moved into `Default`, other files left, a failed move undone), moving
  the save location (a clash refused; renames; copies to another file system, checked, then the sources deleted),
  the settings split (including "use the PC's value") and the engine info's parsing and F4 layout. Mod packages
  (`TestModManifests`, `TestModOrder`, `TestModTablePatches`, `TestModContents`): manifest parsing, the mod list's round
  trip, the built-in folders left out, the list's order with Requires and After, missing requirements, declared
  conflicts, cycles, duplicate ids; table patches read against a made-up schema (rows by index and by key,
  constants, strings with an append, raw bytes; the refused ones), merged field by field (later wins, the conflict
  reported, the merged text loaded over an image), the archive, table field and redraw conflicts between two
  packages, a package with a bad patch not loading, and the validator's warnings (a file the install has, a whole
  dump, a language id). With
  `SBX_TEST_SBX_XEX` and `SBX_TEST_ITC_XEX` set (each a disc image, an extracted folder or the `default.xex`), it
  also runs the golden test: the image map and the tables built from ITC's executable through the repo's
  `assets/REMAP/itc_image_map.tsv` (or `SBX_TEST_IMAGE_TABLE`) must be byte for byte the ones from SBX's;
  `SBX_TEST_TABLES` names a `TABLES.xml` for the table dumps (without it only the image map is compared; without
  the install table this part is skipped). The golden tables test (the same two variables): every table dumped from
  ITC's own image map through the itc builds of `SBX_TEST_TABLES` (else the repo's `data/TABLES.xml`, with its
  corrections file) must be SBX's file byte for byte; it prints the tables the same, corrected (with how many take
  deltas) and can't be made (with bytes), and checks the install from ITC refuses exactly while some can't be made,
  else dumps every table. `SBX_TEST_TABLES_OUT=<folder>` writes ITC's files there for
  `tools/derex/image_coverage.py --image <SBX.image> --tables <folder>` (the image built from them against SBX's).
  The other-build format itself (moves, pointers, id shifts, constants at their own place, a missing table; deltas
  from a corrections file and inline, the table left out without the file, a file that doesn't match refused) is
  tested on a made-up image.
  The table tests: the file format on a made-up image (every type, hex and float forms, edits, files that don't
  fit), `--dump-tables` on a test install (a table a newer schema adds, an edited file kept), patches on a made-up
  layout (rows by index and by key, constants, strings, raw bytes, labels, applying them back, mistakes refused) and
  `--diff-tables` on a test install (against the image, not an edited installed file), and the round trip on
  the real image: every table in the repo's `data/TABLES.xml` (or `SBX_TEST_TABLES`) dumped from SBX's executable
  (`SBX_TEST_SBX_XEX`, else the repo's `assets/default.xex.decrypt`), its fields cleared in a copy, read back from
  the dumped text and compared with the image byte for byte (skipped without the executable).
- `tests/launcher/run_image_tests.ps1`: installs from real disc images into a scratch folder and compares the result
  with `tests/launcher/expected/*.xml` (paths, sizes and hashes only, never content). The first run writes the
  expected files for review. With both discs it also checks that the two installs' `IMAGE/SBX.image` are the same.

## To test

- Home, top to bottom: the disc installs, Language, Profile (list, New, Rename, Copy, Delete,
  Achievements), Region, Save location (Open, Change, Default, Portable; the path under it), Play; no Profiles or
  Online tab. Not set up or no game folder: the same without Play. The labels line up in English and Japanese.

- Languages: Home's Language list to Japanese (JP): the whole window switches at once, Japanese drawn (not boxes);
  the Game > Language row on its settings tab shows the same value, and the PC's `SBX/sbx.toml` has `language =
  "JP"`; Play: the game starts in Japanese. Back to Automatic: the system's language (English on an English
  Windows, Japanese on a Japanese one), the launcher and the game alike. Change the row on the settings tab: Home's
  list follows. Another profile: the same language. A profile `sbx.toml` with `language =` from an older version:
  ignored, a warning in the log. Home's Achievements button: the list for the
  selected profile (Japanese texts in Japanese), Close or Esc; no Achievements tab any more.

- Loose data: Unpack data (or `sbx --unpack-data`): `ASSETS\DATA\BUILD` gets `BUILD.xml`, `CARS\Z33\GARAGE\...`,
  `GLOBALS\TABLES\car_specs.bin` and the rest, about 2.5 GB; Play: the log says "overlay: DATA/BUILD: 7937 files from
  136 TOCs" and "overlay: PATCH_DATA: N ids over DATA's", the game plays as before (a race, the garage, the
  dealer). Edit one loose file (a texture) and see it in game; Verify lists it, Restore unpacked puts it back. With
  the courses: `DATA\BUILD_CRS`, the same race on the same map. The gameplay fingerprint is the same as without
  the loose folders (`packages: gameplay fingerprint ...`). Then `sbx --write-stock-hashes SBX\STOCK_HASHES.tsv`,
  copy it to `sbx_pc\data` to ship.
- Mods: put a package in `SBX\ADDON_DATA\<folder>` (a `MOD.xml` and, say, `TABLES\CarTires.xml` changing one
  row, and a `BUILD\00000072.bin`): the Mods tab lists it off; tick it, check `SBX\mods.xml`; Play, and the log
  has "packages: 1. ...", "packages: table CarTires: 1 patches merged" and the gameplay fingerprint. A second
  package giving the same id: both listed with a conflict, the lower one wins; Up/Down swaps them. A package with a
  bad table patch shows its error and doesn't load. `sbx --validate-mods` prints the same.
- New files and text: a package with `<Asset Key="TEST.file" Path="test.bin"/>` and `<Strings Path="STRINGS"/>`
  (`STRINGS\EN.xml`, `<String Key="test.name">Test</String>`): the Mods tab's "New files and text" lists
  "new file TEST.file: id 24368" and "text test.name: id 8192 (EN)"; `--validate-mods` prints them. The engine's log
  (Play): "packages: 1 new files (ids 24368+), 1 new strings (ids 8192+, in EN)", with `--log_patch_loads` the
  file's line. A second package giving the same key: a conflict, the later one wins.

- Windows: first start of the new `sbx.exe` with existing saves in `Documents\Shutokou Battle X`: the log lists
  `B13EBABEBABEBABE` (and `achievements`) moved into `Default\saves` (`Default\achievements`); Play; the career
  loads and F4's Achievements tab shows the old unlocks.
- Home's profile area: New, Rename, Copy (the copy has the same saves and unlocks, the original's are untouched), Delete;
  the achievement counts. Change to a folder on another drive with Move profiles (copied, then the old folders go),
  then Default back; Change to a folder that already has a `Default` folder (Move is refused); Portable on and off
  (asks to move the profiles to `Saves` beside `sbx.exe` and back).
- Settings tabs: the same tabs and groups as F4; change a Graphics setting and a Game > Title one, check
  `SBX\sbx.toml` and `<save location>\<name>\sbx.toml` and the "Kept in" column, Play and see them in F4; Reset
  the Title one (back to the PC's value, its line gone from the profile's file). Change the Region on Home,
  check it lands in the profile's file. A second profile doesn't see the first one's region; online, each plays as
  its own name.
- The engine info: the first open runs `sbx_pc.exe --engine-info` (no window should flash for long); a rebuilt
  engine makes `engine_info.xml` again.
- Uninstall with both discs: ITC first (SBX keeps working); install ITC again, uninstall SBX:
  it asks for the ITC disc, copies the shared files, then the game runs from ITC alone. Uninstall the last disc:
  only `game.xml`, `TABLES.xml`, `KEYS.xml`, `itc_corrections`, `REMAP` and the engine stay.
- `install.xml` after any install has no `From`; an old one still loads.
