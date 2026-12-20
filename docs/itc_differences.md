# The tables that differ in Import Tuner Challenge

What the 179 tables were that the other disc's executable (build `itc`, Import
Tuner Challenge) couldn't give with moves, pointers and id shifts alone, and how
they're made now (`docs/game_data.md`, "Tables in the executable";
`src/launcher/table_dump.h`, "Other builds"). Worked out with
`tools/xex_tables/itc_tables.py` (its report: `tools/xex_tables/itc_tables.tsv`)
from both discs' image maps.

In short: 25 of them only looked different (archive ids and pieces the tool had
placed wrong); the other 154 hold data that differs and take deltas
(`data/itc_corrections/itc.xml`). Of those, most is the Xbox 360 SDK's library
data (ITC was built with a later SDK: the shader compiler, Direct3D, the C
runtime, Xbox Live's message table, the executable's headers); the game's own
differences are the paint editors' layouts, the plate, the garage camera presets,
string ids, a few tuning numbers and texts.

| | Tables | Bytes | Differing bytes | Corrections |
|---|---|---|---|---|
| Archive ids and misplaced pieces | 25 (22 named) | 2,296 | none | id shifts, moves, a pointer |
| Game data that differs | 42 (22 named) | 67,770 | 3,645 | 9,492 bytes of deltas |
| SDK library data and headers | 112 (7 named) | 148,771 | 12,314 | 62,805 bytes of deltas |

The corrections file is 79,630 bytes (19 KB compressed): 942 `<Delta>`s, 14,822
byte deltas and 1,391 number values (a repeat written once). The 154 tables' itc builds in TABLES.xml
add 49 KB (moves, pointers, id shifts). An install from ITC's disc now dumps all
3,329 tables, each SBX's file byte for byte (the golden test), and
`image_coverage.py` on them builds SBX.image exactly.

The deltas give SBX's executable data. Tables that describe or index the archive
files (string ids, the presets index, the TOC header copies) are right with
SBX's archive files; an install from ITC alone reads ITC's archive through
`REMAP/itc_build_map.xml`, so whether those files match SBX's is a question for
the build map, not the tables.

## Archive ids and misplaced pieces (no deltas)

ITC's main archive has an extra entry by BUILD id 22558 and another by 22838
(the first ids seen shifted), so its ids from there on (all of BUILD_CRS too)
are SBX's plus 1 or 2.
The id ranges were split too finely and some tables were matched to the wrong
place (sequential id lists match themselves shifted by a word), so these tables
looked different. Placing each at the address the located tables' pointers or
the code give, and finding the id ranges over larger gaps, makes them id shifts.

| Table | What | Correction |
|---|---|---|
| `CoursePlace0Header` ... `CoursePlace7Records` (14) | The course table's headers and records (pool assets, collision mesh, route, set files, areas) | BUILD_CRS ids +2 |
| `EngineSoundBankIds` | The car sound banks' BUILD ids | ids +2 |
| `RivalLogoTextures`, `FontPageAssets`, `StringFileAssets`, `RaceMovieAssets`, `OtherMovieAssets`, `FrontEndScenes` | BUILD ids of rival logos, font pages, string files, movies, the front end's scenes | ids +1 or +2 |
| `Unnamed_825F0AB8`, `825F0B08`, `825F0B10` | Single BUILD ids | ids +2 |
| `MovieList` | Pointers into `MovieNames` (it was refused only because `MovieNames` was) | none new |

## Game data that differs

The likely effect is what the game would do with ITC's values in place of
SBX's (the deltas prevent it).

| Table | Reader | What differs | Bytes / differing | Likely effect with ITC's values |
|---|---|---|---|---|
| `AreaLayouts` | `sticker_editor.cpp` | The sticker areas' x, y, size and place scales: 72 rows' x and y, 92 rows' scales | 2,944 / 1,312 | Stickers placed and sized for ITC's car textures: off on SBX's cars |
| `PageLayouts` | `vinyl_editor.cpp` | The vinyl pages' x, y and scales, nearly every row | 736 / 656 | The same for the vinyl editor's pages |
| `PlateSlots` | `car_models.cpp` | Rows 5-10's x and y (6 of the 11 slots placed differently) | 176 / 48 | Those plate slots read from other places of the vinyl sheet: a garbled plate |
| `GarageCameraPresets` and `Unnamed_82617618`, `82617AA0`, `82617F28`, `8261D540` (the same rows' tail) | `type67_modes.cpp` | Stage commands 26-30 and 33's preset numbers in 40 of 50 model blocks, and the same in the four tail tables (SBX 90-127, ITC 310-387) | 58,880 / 1,007 | Those garage shots pick other presets: wrong angles, or past SBX's presets file |
| `LocationCards` | `location_screen.cpp` | Every card's text and word 12: string ids one lower | 288 / 96 | Each opponent card shows the string before its own |
| `StringIdBounds` | `strings.h` | Each string file's first id: files 1-4 one lower, file 5 84 lower, files 6-17 175 lower | 72 / 68 | Every string past file 0 looked up in the wrong place: wrong text throughout |
| `Type6CourseStrings`, `Type8CourseStrings`, `TimeAttackCourseStrings`, `RankingCourseStrings` | `type67_lists.cpp`, `type8_lists.cpp`, `online_mode.h` | Course names' string ids, rows 3 and 5-7 | 32-36 / 16 each | Wrong course names in those lists |
| `Type7ItemStrings`, `Type7DetailStrings`, `Type8ColorItemStrings`, `Type8ColorDetailStrings`, `Type12RowHelp` | `type67_lists.cpp`, `type8_lists.cpp`, `type12_screens.cpp` | One or three string ids (ITC: other ids or 0) | 16-36 / 4-12 each | A wrong or missing item, detail or help line |
| `OnlineTexts` | `online_results.cpp` | `no_rematch_text`, "セッションは既に解散されています。" (the session has already ended); ITC has other text there | 620 / 36 | ITC's bytes as Shift-JIS: garbage text |
| `PostEffectDescriptions` | `post_effect_objects.cpp` | Rows 9, 10, 12's two sort keys: 257 against 258 | 540 / 24 | Three post effects drawn in another order |
| `EventGroupCaps` | `race_event.cpp` | The four groups' caps: 16, 16, 8, 8 against 12, 14, 6, 6 | 8 / 8 | Smaller event groups |
| `RaceOverlayConstants` | `race_overlays.cpp` | `spark_fall`, `spark_streak_fall`, `spark_speed_back` (-0.04, -0.05, -0.03 against -0.06, -0.03, -0.05) | 216 / 12 | Sparks fall and trail differently |
| `SceneConstants` | (constant) | `unknown_82005FB8`'s second and third floats swapped (127, 60) | 369 / 8 | Unknown (a scene scalar pair) |
| `SystemConstants` | `archive.cpp` | `build_toc_header`, `crs_toc_header`: the copies of the archives' TOC headers (count and hashes) | 145 / 24 | Each disc's own archives; SBX only logs when the sizes don't match |
| `MovieNames` | `movie_player.cpp` | The 4 bytes after the last name (ITC has other data there) | 336 / 4 | None (past the strings) |
| `Unnamed_82001BEC` | none found | Two sizes beside `DATA\AUDIO\CAR_SE.XWB` (666, 674 against 668, 676) | 452 / 2 | Unknown (a wave bank list) |
| 15 other unnamed: `Unnamed_820029C8`, `82002A30`, `82006660`, `82006838`, `82007F50`, `82007FB4`, `820085D8`, `82008CE0`, `82008E48`, `82009300`, `82009734`, `8200A33C`, `8200A52C`, `82010020`, `82011DB0` | none found | Menu and HUD byte lists (x places, widths: SBX's 0x98 against ITC's 0x8C and the like), a few floats (0.4 against 0.6) | 1,704 / 248 | None found (no native reader yet); the original code's, if anything |

## SDK library data and headers

ITC was built with a later Xbox 360 SDK (its shader compiler is 2.0.3204.0
against SBX's 2.0.2602.0, its source paths `jun06` against `mar06`). None of
this is the game's data, and the native code doesn't read it (the HLSL compiler
is never reached: `shader_compile.cpp` answers its compiles), so ITC's values
would change nothing in the game; the deltas only keep the image exact.

| Group | Tables | Bytes / differing | What differs |
|---|---|---|---|
| Xbox Live's message table (`offline_answers.cpp` copies its header at network start) | `OnlineMessageHeader`, `OnlineMessageLookup`, `OnlineMessageRecords`, `OnlineMessageData`, `Unnamed_8264D184` (its size) | 19,535 / 2,863 | The service table (`/xmatch/...`, `/xqry/...` and the rest): 177 messages against 176, ids, offsets and the data moved |
| The shader compiler's parser tables | 58 `Unnamed_8202A760` to `Unnamed_8202D4A4` | 19,768 / 6,902 | Halfword parser tables; parts have no counterpart in ITC (their bytes are all deltas) |
| The shader compiler and microcode assembler | 30 `Unnamed_82016F40` to `Unnamed_8204A778` | 98,016 / 1,240 | Versions, source paths, messages, a few constants |
| Direct3D and the GPU | `RenderStateDefaults` (row 57's default, `device_create.cpp`), `DeviceConstants` (`device_word_source`), 8 unnamed (`Unnamed_82000914`, `82012150`, `82013390`, `820133C8`, `820137E8`, `82013D80`, `82628E90`, `82629010`) | 5,700 / 925 | The hang diagnostics' texts, PIX markers, a render state's default, device words |
| The C runtime | `CRuntimeConstants` (`count_output_setting`: its encoded value), 4 unnamed (`Unnamed_82065AD8`, `8206F190`, `8262C4A4`, `8265BBB8`) | 4,720 / 175 | Math constants laid out differently, the `%n` setting's cookie |
| The executable's headers and debug info | `Unnamed_8200003C`, `820001B0`, `820001D0` (the PE header, its Rich header, the section table), `Unnamed_82073BB8` (the debug directory: `e:\Xenon\prj\...` against `e:\Xenon_us\...`) | 1,032 / 209 | Sizes, addresses, timestamps, the PDB path |
