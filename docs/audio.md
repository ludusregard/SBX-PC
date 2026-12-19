# Audio

How the game's sound works, layer by layer: the libraries, the files, the
code that loads and plays them, and where each part can be replaced.
Formats of other data are in `docs/game_data.md`; function details in
`docs/functions.md`; custom music in `docs/custom_music.md`.

Traced from the code and the bank files; labels marked "probably" come
from the code's shape and are still to be checked in play ("Not known yet"
at the end).

## The stack

```
 game code (menus, the race scene, the cars)
   |                              |
   | cues (effects, music)        | car sounds (raw voices)
   v                              v
 AudioManager 0x82117000-0x8211A000    CarSounds 0x8210CB10-0x82110180
   (33-slot vtable, 3 bank slots)        (7 car slots, own submix + reverb)
   v                              |
 XLAudio 0x825820C8-0x82582D00    |
   (Genki's XACT wrapper)         |
   v                              |
 XACT 0x825A0000-0x825BFFFF       |
   v                              v
 XAudio 0x82440000-0x82468000 (voices, mixer, X3DAudio)
   v
 render driver -> ours (native_audio.cpp, output*.cpp); XMA -> ours (xma_stream.*)
```

- There are two paths. Everything except the cars is an XACT cue played
  through the game's `AudioManager`. The cars play raw XAudio voices
  ("Car sounds" below) and never touch XACT.
- Every cue in the game is trivial: one cue, one sound, one wave, a
  category (Default or Music), a fixed volume, and (music only) an infinite
  loop. There are no RPCs, DSP presets, variations or 3D cues in use, and
  the engine sounds don't use XACT's variables.
- Movies play through our own player (`src/movies/`), not this stack.
- Voice chat has its own library (`0x8255xxxx`-`0x82564xxx`); its worker is
  skipped (`src/game/voice.cpp`, `native_voice`: the game gets a null voice engine and the library never runs).

## XAudio and the output

- `XAudioInitialize` (`0x82443668`) is called once, from XLAudio
  (`sub_82582450`): 6 channels, 48 kHz.
- XAudio mixes every voice on the CPU into 6-channel frames (256 samples a
  channel, big-endian floats, about 5.3 ms at 48 kHz) and hands each frame
  to the render driver, which the game reaches only through the driver
  object's vtable:

  | Function | Kernel call |
  |---|---|
  | `AudioRenderDriver::Register` (`sub_8244D0A0`) | `XAudioRegisterRenderDriverClient` |
  | `AudioRenderDriver::Submit` (`sub_8244D128`) | `XAudioSubmitRenderDriverFrame` |
  | `AudioRenderDriver::Destroy` (`sub_8244D188`) | `XAudioUnregisterRenderDriverClient` |

  These are ours, always on (`src/audio/native_audio.cpp`; the output in
  `src/audio/output.cpp`, `audio::Output`, and `output_mix.cpp`): one
  thread runs each client's mixer whenever SDL3 has played a frame and
  sleeps otherwise, instead of the SDK's Audio Worker (which polls a
  9-handle wait, most of a core).
- `--sbx_audio_output` (Overrides > System, off by default, restart; needs
  the CMake option `SBX_KERNEL_IMPORTS`, on by default): the output with no
  SDK audio system. The runtime's audio slot holds only a hook that opens
  and closes `audio::Output` (until SBX's own `main()`); the SDK's XMA
  decoder isn't set up. The driver's three functions and the buffer's
  description (`sub_82448738`) are the game's own in C++, calling the five
  render driver imports, which SBX answers (`src/audio/output_driver.cpp`)
  as ReXGlue v0.10.0 does: `XAudioRegisterRenderDriverClient` (the record
  {callback, argument}; `E_INVALIDARG` for no record or a 0 callback,
  `STATUS_UNSUCCESSFUL` when the output doesn't open, else the handle
  `0x41550000` + the client's index), `XAudioUnregisterRenderDriverClient`
  and `XAudioSubmitRenderDriverFrame` (success; the client's index is the
  handle's low half), `XAudioGetVoiceCategoryVolumeChangeMask` (mask 0,
  after a 1 us sleep, as ReXGlue) and `XAudioGetVoiceCategoryVolume` (1.0).
  Where ReXGlue's answer isn't defined, SBX's: a handle naming no client
  logs once and answers success; a ninth client is refused. With
  `--sbx_kernel_threads` the mixer runs on a guest thread SBX's kernel makes
  at the first registration (128 KB stack, the title process), the mixer
  callback called through SBX's call table (else ReXGlue's function table);
  without it on the SDK's host thread through the SDK's dispatch, as
  before. `audio_maxqframes` and `audio_mute` are SBX's settings either way.
- With the setting off the SDK's audio system (`SbxAudioSystem`) owns the
  output: the SDK's XMA decoder set up and shut down (it has nothing to
  do), the mixer on the SDK's host thread, the driver's functions calling
  the output directly with handles of SBX's own (`0x5342xxxx`). The samples
  are the same both ways (A4's offline render test).
- XMA, the console's compressed format, is decoded by our own code, always
  on (`src/audio/xma_stream.*`, `xma_packets.*`, `src/hooks/xma.cpp`;
  FFmpeg's `xma2` decoder). The game's XMA objects are ours: a source
  voice's XMA object (voice +180, reached only through the library's 23
  XMA helpers, `0x82445678`-`0x82446490`) is a handle for a stream that
  decodes the sound host-side, a little ahead of the reading (as the 360's
  output ring did), and copies the samples at its position into a guest
  staging buffer the voice's mixer reads. The start and loop points are
  resolved once the data up to them is fed, and a loop wraps where the
  decoded samples end (`bgm_tmp_04`'s loop end is 290 samples past them).
  The sounds' data is at 0xE0000000 and up, which sits 4 KB further on in
  host memory, so it's read with `REX_RAW_ADDR`, not `base + address`. The
  library's flush calls the input position query `sub_82446018` (answered
  0, logged once); there is no frame walk. The game imports only
  `XMACreateContext` and `XMAReleaseContext`.
- Other audio imports: `XAudioGetVoiceCategoryVolume` and
  `XAudioGetVoiceCategoryVolumeChangeMask` (XAudio's mixer, `sub_824447B8`,
  asks both every frame: the change mask for the driver's handle, then the
  volume of categories 0 and 1 whose bit is set).
- X3DAudio (`X3DAudioInitialize` `0x82464B20`, `X3DAudioCalculate`
  `0x82465CB8`) has two instances, both 5.1 (speaker mask 0x3F): XLAudio's
  (for cues) and the car sounds' at `0x826B5970` (set up by `sub_82110180`).
- Who makes voices: source voices (`0x82443670`) only the car sounds
  (`sub_8210D1D8`), XACT and voice chat; the one submix voice
  (`0x824436D0`) is the car sounds' (`[0x826B5924]`, "Car sounds" below).

## XACT

Microsoft's engine, linked in, with an XACT2-style interface. The engine
(`XACTCreateEngine`, `sub_825A4B68`, object at `[0x829738D8]`) has its
vtable at `0x820721A0`. The slots the game uses, all through XLAudio:

| Slot | Call |
|---|---|
| 2 | Initialize (the XGS buffer; notification callback `sub_825828C0`) |
| 4 | DoWork |
| 5 | CreateSoundBank |
| 6 | CreateInMemoryWaveBank |
| 10 | GetCategory |
| 12 | SetVolume(category, volume) |
| 13 | Pause(category, pause) |

A sound bank's slot 0 is GetCueIndex and slot 1 Prepare(index, 0, &cue).
A cue's slot 0 is Play, 1 Stop (always immediate), 2 GetState (0x04
prepared, 0x20 stopped), 3 Destroy, 15 Apply3D. Every wave bank is created
in memory (none streams), and no global variable is ever set.

## XLAudio

Genki's thin wrapper (`.\Src\XLAudio\XLAudio_Engine.cpp` in its asserts):
each call is one XACT call and an error print.

| Function | What |
|---|---|
| `sub_82582450` | `XAudioInitialize` (6 channels, 48 kHz) |
| `sub_82582510` | `X3DAudioInitialize`; 6-channel DSP settings at +0x4C |
| `sub_825828F0` | `XACTCreateEngine` and Initialize from a game file (the XGS) |
| `sub_82582578`, `sub_825826A8` | A wave bank from memory |
| `sub_82582610`, `sub_82582738` | A sound bank from memory |
| `sub_825827C8`, `sub_82582800`, `sub_82582820`, `sub_82582840` | A category: get, set volume, pause, unpause |
| `sub_825828A8` | DoWork |
| `sub_825820C8` | `Emitter::Emitter`, the cue holder (0x12C bytes): the cue at +0, its emitter, its DSP settings at +0x88 |
| `sub_82582260` | Prepare a cue (bank, index) and apply its 3D |
| `sub_82582350`, `sub_82582370` | Play, stop (immediate) |
| `sub_82582300` | Destroy the cue |
| `sub_825823A0`, `sub_825823F8` | Not stopped; prepared |
| `sub_82582860` | `X3DAudioCalculate` (flags 0x3D) for the cue |
| `sub_82582AD8` | A cue's index by name |
| `sub_82582B60` | `Listener::Listener`: front +0, top +0xC, position +0x18, velocity +0x24, distances +0x30, +0x34 |

## AudioManager

The game's sound API: one object, 0x658 bytes, made at boot
(`sub_82119D08` from `sub_82094BB8`, with the engine name `txr_xact` and 3
bank slots), kept at `[0x826B5960]` (set by `sub_82110180`). Vtable
`0x82008318`.

Layout: +0xC the app; +0x10 the XLAudio engine; +0x5B0 the listener;
+0x5EC, +0x5F0 the bank slots (a vector of `BankPair*`); +0x5F8 the playing
one-shots (a list); +0x604 the handle sounds (a list); +0x610 the next
handle; +0x614 the name; +0x630 the XGS load task.

The constructor (`sub_821199B0`) queues the XGS load (`sub_82118818`:
`data\audio\%s.xgs`, so `TXR_XACT.XGS`) and joins the run loop: its update
`sub_82119288` (DoWork, every sound's update, finished sounds dropped) is a
tick handler, so it runs every pass of the run loop (every rendered frame
with subtick), and `sub_821192F8` listens for app events (on 5 it releases
every sound; on 6 it registers again: suspend and resume, probably).

| Slot | Function | What | Callers |
|---|---|---|---|
| 0 | `sub_82119620` | Destructor | |
| 1 | `sub_82118020` | Any slot still loading | |
| 2 | `sub_82118158` | A slot by name | |
| 3 | `sub_821180E0` | The first free slot | |
| 4 | `sub_82118220` | Load(slot, name, flag, wave id, sound id) | `Bgm::Load` |
| 5 | `sub_821182F8` | Release a slot | 14 |
| 6 | `sub_82118368` | Slot still loading | 12 |
| 7 | `sub_821183D8` | Slot loaded | |
| 8 | `sub_82118448` | Slot empty | 7 |
| 9 | `sub_82118488` | A cue's index by name | |
| 10 | `sub_82119808` | Play a cue, 2D (slot, cue, volume) | `MenuSound::Play`, `Sound::Play` |
| 11 | `sub_821197D8` | Play a cue, 3D | none found |
| 12 | `sub_82118BC0` | Stop a slot's one-shots | none found |
| 13 | `sub_82118C60` | Stop a cue (slot, cue) | 47 |
| 14 | `sub_82118D28` | Is a cue playing (slot, cue) | 38 |
| 15 | `sub_82119860` | Play with a handle (returns its id) | none found |
| 16-22 | `sub_82118F60`-`sub_821190D0` | A handle's position, (nothing), 3D flag, both, start, stop, release | none found |
| 23 | `sub_82118E40` | Release every handle | `sub_821192F8` |
| 24 | `sub_82119220` | Update the handles | |
| 25-27 | `AudioManager::SetListenerPosition`, `SetListenerOrientation`, `SetListenerVelocity` | The listener | `RaceSounds::SetListener` |
| 28 | `sub_82117F88` | The listener's distances | |
| 29 | `sub_82117FD0` | A category by name | volume and pause code |
| 30 | `sub_82117FD8` | A category's volume | the volume options, the fades |
| 31, 32 | `sub_82117FE0`, `sub_82117FE8` | Pause, unpause a category | the race pause |

"None found" means no call through `[0x826B5960]`: library code the game
doesn't use, probably.

- **BankPair** (0x70 bytes, `sub_82117E70`; its load `sub_82117A30`): +0x24
  the XLAudio engine, +0x28 the name, +0x44 a flag (0 in every call), +0x48
  and +0x4C the wave and sound bank holders, +0x50 the slot, +0x54 and +0x58
  the wave and sound bank archive ids, +0x5C and +0x60 their sizes, +0x64
  and +0x68 their buffers, +0x6C and +0x6D the loaded flags (set by the
  archive callbacks `sub_821178E0`, `sub_82117938`; for slot 2
  `sub_82117990`, `sub_821179E0`). Slot 2 reads into fixed buffers
  (`[0x826B5968]`, 3 MB, the wave bank; `[0x826B596C]`, 512 bytes, the
  sound bank; both allocated by `sub_82110180`); the other slots allocate
  for each load.
- **Sound** (0x18 bytes, `sub_821174B0`): +0 the bank interface, +4 the
  cue holder, +8 3D, +9 play again when stopped, +0xA active, +0xB start
  pending, +0xC its handle, +0x10 the slot, +0x14 the cue. Its update
  (`sub_821175A0`) plays it once prepared, applies its 3D, and prepares and
  plays a stopped sound again when +9 is set.
- **`AudioManager::PlayCue`** (`sub_821196D0`) makes a Sound, sets it up,
  runs its update once and starts it; it's dropped once it stops. With
  subtick it starts nothing on menu redraw passes
  (`src/subtick/per_frame_logic.cpp`).

### The bank slots

| Slot | Bank | Loaded | Cues |
|---|---|---|---|
| 0 | `SB_SYSTEM_SE` (22885, 22886), kept for the whole run | At boot (`sub_82110180`) | 20 effects |
| 1 | `BGM_SYSTEM` (22987, 23005), the menu music | By `sub_82107A38` (every Draw pass) while the game mode at `0x825F3264` is a front-end mode (2, 4-10, 12); released when it isn't | 4 songs |
| 2 | One `bgm_tmp_NN` at a time | By `Bgm::Load` from the race scene and the music select | cue 0 |

The game modes (`sub_821078D0`, a mode's object by its id): 1 the race,
2 the garage, 4 the title, 5 the parking area (its handlers sit with
`ParkingArea::DrawScene`), the others not identified yet.

## The files

The banks are in `BUILD.DAT`, except four that are loose files on disc
(the loose-file table, see `docs/game_data.md`):

| Id | File | What |
|---|---|---|
| 22884 | `DATA/AUDIO/TXR_XACT.XGS` (loose) | Global settings |
| 22885, 22886 | `DATA/AUDIO/SB_SYSTEM_SE.XSB`, `.XWB` (loose) | Menu and HUD effects |
| 22887 | `DATA/AUDIO/CAR_SE.XWB` (loose) | Car effects |
| BUILD 22888-22928 | `<sound>_off` wave banks | Engine sounds, the base layer (41) |
| BUILD 22929-22969 | `<sound>_on` wave banks | Engine sounds, the throttle layer (41, same order) |
| BUILD 22970-22986 | `bgm_tmp_01`-`17` sound banks | Music |
| BUILD 22987 | `BGM_SYSTEM` sound bank | Menu music |
| BUILD 22988-23004 | `bgm_tmp_01`-`17` wave banks | Music |
| BUILD 23005 | `BGM_SYSTEM` wave bank | Menu music |

The engine sound sets, in order: `AE86_RED`, `CELESIOR`, `CROWN_A`,
`FC3S`, `IMP_NORM`, `IMP_TUNE`, `JZA70_SOARA`, `JZA80`, `MARKX`, `R32`,
`R32_TUNE`, `RX8`, `S13_TUNE`, `S16`, `S16_WHITE`, `V36_SKYLINE`, then
the generic sets `OP_1`-`5`, `RO_1`-`5`, `S4_1`-`5`, `S6_1`-`5`,
`V6_1`-`5` (names from each bank's header).

`DATA/AUDIO/` on the disc also has loose copies of every bank above, plus
some the archive doesn't have: `bgm_tmp_18`, `CELESIOR.xwb` (no
`_on`/`_off`), `Wave Bank.xwb`, `Sound Bank.xsb` (one cue,
`test128sample`: a tool test) and `Sound Bank 2.xsb`. The game reads the
archive copies.

### Formats

**`TXR_XACT.XGS`** (`FSGX`): three categories, Global, Default (the
effects) and Music; seven variables, all XACT's own (NumCueInstances,
AttackTime, ReleaseTime, OrientationAngle, DopplerPitchScalar,
SpeedOfSound, Distance). No RPCs, DSP or compression presets.

**Sound banks** (`KBDS`, version 37, big-endian, packed):

| Offset | What |
|---|---|
| +0x04 | Version (u16), then a CRC (u16) |
| +0x08 | Platform (u8, 3) |
| +0x09 | Simple cues (u16) |
| +0x0B | Complex cues (u16) |
| +0x11 | Wave banks (u8) |
| +0x12 | Sounds (u16) |
| +0x18 | Cue name table length (u16) |
| +0x1A | Simple cue table (u32 offset): 5 bytes a cue, flags then the sound's offset |
| +0x1E | Complex cue table (u32, -1 for none) |
| +0x22 | Cue names (u32): zero-ended, in cue order |
| +0x32 | Wave bank names (u32): 64 bytes each |
| +0x3E | Sounds (u32) |
| +0x4A | The bank's name (64 bytes) |

A sound: flags (u8, bit 0 complex), category (u16), volume (u8), pitch
(s16), priority (u8), length (u16); a simple sound then has its wave index
(u16) and wave bank (u8), a complex one its tracks. Every bank in the game
reads with this.

**Wave banks** (`DNBW`, version 37, big-endian): five regions at +0x08
(offset, length each): the bank data (flags, entry count, name at +8,
entry size at +72), the entries, two unused, the wave data. An entry is 40
bytes: flags and duration, the mini format (codec in bits 0-1: 0 PCM, 1
XMA; channels in bits 2-4; rate in bits 5-22), the play offset and length
in bytes, the loop start and length (bytes, for PCM too), 16 zero bytes. The
engine banks and `car_se` are 16-bit mono PCM at 44.1 kHz; the music is
stereo XMA (one wave a bank, about a minute, with loop points); the menu
effects are mono XMA.

**XMA data** is in XMA1-style packets: each packet's 32-bit header has a
sequence number in its top 4 bits and no frame count, and the payloads
after the headers form one bitstream in which each frame starts with its
15-bit length in bits (the field included) and may run across packets.
Every stream is single (each packet's skip count is 0). Frames are found
by walking them (`src/audio/xma_packets.cpp`); a decoder that trusts the
headers' frame counts cuts the sounds short and loses the music's loop
points. Checked on `SB_SYSTEM_SE` and `bgm_tmp_04`.

## The game's sounds

### Menu and HUD effects (slot 0)

`MenuSound::Play(cue)` (`sub_82110318`) plays slot 0's cue at volume 1.0
(through the audio object's slot 10, +40).
Every `SB_SYSTEM_SE` cue is category Default, volume byte 90, one mono XMA
wave of the same index, no loop. The callers, by cue (constant arguments
only; 6 calls pass a variable):

| Cue | Name | Length | Calls | Where (probably) |
|---|---|---|---|---|
| 0 | `se00` | 0.42 s | 206 | Confirm (the only sound of the OK-only dialogs, `LoadPage::Note`, `SavePage::Note`) |
| 1 | `se01` | 1.45 s | 1 | The title screen's start (`TitleScreen::Update`) |
| 2 | `se02` | 0.73 s | 146 | Cancel, back |
| 3 | `se03` | 0.37 s | 14 | |
| 4 | `se04` | 0.15 s | 227 | Cursor move (with 0 in the yes/no dialogs) |
| 5 | `se05` | 1.07 s | 50 | Page changes |
| 6 | `se06` | 0.24 s | 2 | The pause menu opening (`sub_8220D7C0`, `sub_8220F118`) |
| 7 | `se07` | 0.48 s | 1 | The race HUD (`sub_822124F8`) |
| 8 | `se08` | 0.88 s | 2 | The countdown (`RaceHud::RunCountdown`, `sub_82213B90`) |
| 10 | `se10` | 0.80 s | 1 | The countdown's end (`sub_822107D0`, which also waits on it) |
| 12, 13, 15 | `se12`, `se13`, `se15` | 0.92, 0.32, 0.87 s | 2 each | The garage stage (`sub_82177E40`-`sub_82178220`): doors, hood |
| 9, 11, 14, 16-19 | `se09`, `se11`, `se14`, `se28`-`se31` | | 0 | No constant caller |

### Menu music (slot 1)

`Sound::Play(slot, cue)` (`sub_82173710`) with slot 1: cue 0 `COURSEIN`
(5 calls), 1 `GARAGE` (4), 2 `PA` (9), 3 `TITLE` (6). Screens wait for the
bank with slot 6 and stop or check songs with slots 13 and 14. Each song
is a complex sound with one track: one stereo XMA wave, category Music,
volume byte 101, looping.

`BGM_SYSTEM`'s waves (offsets from the wave data's start, 0x800 into the
file; the uses are from play, the cue names don't obviously match them):

| Wave | Wave data (offset, length) | Length | CRC-32 of its first 2048 bytes | Used for (from play) |
|---|---|---|---|---|
| 0 | 0x0, 0x1BD000 | 61.8 s | `E3A47B25` | course select |
| 1 | 0x1BD000, 0xBA800 | 27.2 s | `E66C2C17` | main menu |
| 2 | 0x277800, 0x18F800 | 49.0 s | `C448EE59` | other menus (dialogs, garage, car select) |
| 3 | 0x407000, 0x12B000 | 39.0 s | `4FEB9978` | dialog after some story events |

### Highway and race music (slot 2)

Every change of music bank is a call to `Bgm::Load` (`sub_82106540`; the
menu songs are the exception, above). Its callers, by return address
(custom music tells its categories apart by them: `docs/custom_music.md`,
"Categories"):

| Return address | Function | Music |
|---|---|---|
| `0x82107B38` | `sub_82107A38` | `BGM_SYSTEM` (slot 1, once) |
| `0x82173D80` | `Music::PlayRoaming` (`sub_82173C70`) | `bgm_tmp_06`, or one of 07, 01, 15, 05, 10 at random |
| `0x8217424C` | `Music::PlayRequested` (`sub_821741B8`), bit 0x40 | `bgm_tmp_07`, 01 or 15 by the course variant (`[[0x826B580C]+32]`: 0, 1, 2) |
| `0x8217427C` | the same, bit 0x100 | `bgm_tmp_10` |
| `0x821742AC` | the same, bit 0x80 | `bgm_tmp_05` |
| `0x821742DC` | the same, bit 0x200 | `bgm_tmp_03` |
| `0x8217430C` | the same, bit 0x400 | `bgm_tmp_09` |
| `0x8217433C` | the same, bit 0x800 | `bgm_tmp_17` |
| `0x8217436C` | the same, bit 0x1000 | `bgm_tmp_11` |
| `0x8217439C` | the same, bit 0x2000 | `bgm_tmp_16` |
| `0x82174C84` | `sub_82174AD0` | `bgm_tmp_14` if the race was won, else `bgm_tmp_08` (entry 11 or 12 of the table at `0x82609334`) |
| `0x82262678` | `sub_822624F0` | `bgm_tmp_14` (the win music) |
| `0x822626B0` | the same | `bgm_tmp_08` |
| `0x821B8788` | `sub_821B8580` | any of the 17, by a setting (`[[r31+32544]+740]`): the music select |
| `0x82110280` | `sub_82110180` | `SB_SYSTEM_SE` (slot 0, at boot) |

- **The random roll** is in `Music::PlayRoaming`: by the play mode at
  scene+9652 (the race data's play mode, +827888, copied there by
  `sub_82175238`; 4 is split screen, 5 a replay), play modes 2, 4, 5 and 6
  pick entry 1-5 of the table at `0x82609334` with `sub_8258F558() % 5`;
  others play entry 0.
- **The table at `0x82609334`**: 13 name pointers, entries 0-12:
  `bgm_tmp_06`, 07, 01, 15, 05, 10, 03, 09, 17, 11, 16, 14, 08.
- **Battle music** is requested by `Music::RequestBattle` (`sub_821743B0`)
  as a bit at scene+9644, by the opponent: its record (`sub_821172E0`) byte
  +35 is the rival's class. No opponent, class 0 or above 5: 0x40; class
  1: 0x100; class 2: 0x80; class 3: 0x400 for rivals 383-390, 0x800 for
  392-397, else 0x200; class 4: 0x800 for rival 391, 0x1000 for 398, else
  0x400; class 5: 0x2000. `Music::PlayRequested` plays it and clears the
  bit.
- **The change itself** runs on the tick, in the race sounds' state word
  (scene+9644, the same word as the requests), in every state with a tick
  (`sub_82174668` and its copies, "The race sounds" below):
  1. 0x8000, a change asked for: fade (`sub_821737C8`: the music level
     `0x82606B74` goes down by its saved level x 0.1 a tick, so about 10
     ticks), then Stop cue (2, 0); 0x20 set.
  2. 0x20: once cue (2, 0) has stopped, slot 2 released and the level put
     back (`sub_82173888`); 0x2 set.
  3. 0x2: once slot 2 is empty, 0x4 set.
  4. 0x4: the next bank loaded into slot 2 by the state's pick
     (`Music::PlayRoaming` on the highway, `Music::PlayRequested` in a
     battle, between stages and in a rolling start; after a battle the tick
     loads the win or lose music itself).
  5. Once slot 2 has loaded and 0x10 isn't set: `Sound::Play(2, 0)`; 0x10
     set (the music started).

  Every race music bank holds one cue, so the music is always cue 0 of
  slot 2.

### The race sounds

The race scene's sound handlers run on the scene (r3; `RaceSounds` in
`src/game/race_sounds.h`), registered by `sub_82175238` as (state,
message) -> handler, next state. Message 0 is the tick. The state names
are worked out from the moves:

| State | What (probably) | Tick | Messages: handler -> next state |
|---|---|---|---|
| 1 | Set-up | | 4: `sub_821744D8` (loads `CAR_SE.XWB`, starts the highway music) -> 38, or 24 in a replay (play mode 5) |
| 38 | Driving on the highway | `sub_82174668` | 26 `OnCountdown` -> 23; 14 `OnRollingStart` -> 10; 34, 36 `sub_82174A60` -> 30; 29 pause -> 24; 31 stop the cars -> 24; 49 stop the cars -> 37; 44 `OnAbort` -> 32 |
| 23 | A battle | `sub_82174890` | 34, 36 the battle over -> 30; 19 the battle over -> 38; 29 pause -> 25; 31, 58 stop the cars -> 25 |
| 30 | After a battle | `sub_82174AD0` | 40 `OnLeaveAfterRace` -> 38; 49 the same -> 37; 42 `OnNextStage` -> 17; 44 `OnAbort` -> 32; 31 stop the cars |
| 17 | Between stages | `sub_82174DE8` | 26 `OnStageCountdown` -> 23 |
| 10 | A rolling start | `sub_82174FF0` | 10 `OnRollingStartDone` -> 23; 31 stop the cars; 32 resume |
| 24, 25 | Paused (from 38, 23) | none | 29 unpause, 32 (and 58 in 25) resume the cars -> 38, 23; 44 `OnAbort` -> 32; 49 -> 37; 14 `OnRollingStart` -> 10 |
| 32 | After an abort | | 4 `OnAbortDone` -> 38 |
| 37 | Leaving the highway | `sub_82173900` (the music stopped, the cars paused, once) | 50 `sub_82175198` (the car sounds torn down, `sub_8210FE48`) -> 35 |

- **Pause** (message 29, `sub_821739A8`): every car slot paused
  (`CarSound::PauseAll`) and the Music category paused (slot 31). Unpause
  (`sub_82173A40`) resumes them (slot 32). The effects are never paused.
- **Stop the cars** (31, 49, 58; `sub_82173AC0`): every car slot paused,
  the music left playing. The resume (`RaceSounds::ResumeCars`,
  `sub_82173B18`) calls `CarSound::ResumeAll` on slot 0 seven times, not
  once for each slot; the other cars come back because their update starts
  any voice that should be playing.
- **The battle over** (`sub_82174A60`, messages 34, 36, 19): the effects level `0x82606BC0` x 0 (the cars go silent), a music
  change asked for (0x8000).
- **The system UI:** while `[0x826B7420]` or `[0x826B7424]` is set (the
  sign-in UI or a system message box, set by `sub_8214D900` around
  `XamShowSigninUI` and `XamShowMessageBoxUI`), the car tick pauses every
  car and resumes them after (`sub_82173DE0`, flag scene+9640).
- **Other state bits** (scene+9644): 0x4000 holds the cars (the car tick
  skips them; set with a change by `OnNextStage` and `OnAbort`, cleared by
  `OnStageCountdown`, `OnAbortDone` and `OnRollingStartDone`); 0x20000 the
  cars' sounds built (set by `sub_82174048`). scene+9648 is 1 when the cars
  are to be built, 2 once they run. scene+9656 delays the car tick.

### Car sounds

The cars don't use XACT. Each race car has a car audio object that plays
the engine banks and `car_se` on raw XAudio voices (create `0x82443670`,
submit with loop `0x82442FB8`, play `0x82443070`, stop `0x824430B8`,
destroy `0x82442D80`, state `0x82442F08`, volume `0x824431D0`, pitch in
octaves `0x82443248`, output levels `0x82442EB0`).

- **Set-up:** `CarSounds::Init` (`sub_8210FC00`, from `sub_82175238`)
  makes 7 car audio objects at `[0x826B591C]` (0x4F0 bytes each) and the
  car submix at `[0x826B5924]` (6 channels, 48 kHz, its effect from the
  preset at `0x826065C0`). `sub_82175238` also allocates each slot's two
  engine bank buffers (`0x826C7E1C`, 0x6B080 bytes; `0x826C7E00`,
  0x5D2D0). Torn down by `sub_8210FE48`.
- **Which banks:** `SceneModel::SetUp` (`sub_820DB0C8`) loads a car's
  engine banks by its model kind (`src/game/scene_models.cpp`): 2 the
  player's car, 1 another race car (each by its car's sound record, the
  tier from its parts record), 3 traffic (always record 47). It loads them
  only in a race scene outside game mode 5, so the parking area's cars stay
  silent. Which set each car gets: below.
- **The tick:** `sub_82173DE0`, once a 30 Hz tick from the race sounds'
  ticks in states 38, 23 and 30 (not between stages or in a rolling start): it waits out scene+9656, skips the cars while 0x4000 is
  set or 0x20000 isn't, builds any car whose banks just loaded (its objects
  `sub_8210CB10`, its parts `sub_8210E120`, its curves `sub_8210CEE8`), then
  runs the car's update `sub_8210FFA0` for every race car. So with subtick
  the engine pitch steps once a tick.
- **The update** (`sub_8210FFA0`): the 3D step (`sub_8210E4D8`), the
  engine (`sub_8210E958`, two banks of four looped layers crossfaded and
  pitched by rpm and throttle), then the car_se parts. The submix's effect
  swaps to the preset at `0x82606680` while car+5314 bit 1 is set (a
  tunnel, probably).
- **Volume:** the 3D step multiplies every output level by the effects
  level `0x82606BC0` (in the cockpit view, 0.4 x it, unpositioned). The
  Default category doesn't reach the cars.
- **`car_se`**, by the code that plays each wave: 0 a loop while car+2424
  is set, 1 tire squeal (two voices), 2 road noise, 4 a steady tone
  (car+2944), 5 the blow-off, 6 off-road (once when a wheel reaches a slow surface above 50 km/h), 8 the car+2960 event, 9-11 impacts (9
  + the strength / 3000, up to 2), 12 a scrape (looped), 13-15 the horn (13
  + the car's horn type, held on control bit 0x20000), 17 the pass-by.
  Waves 3, 7, 16 and 18 are never played.

#### The engine banks

Each set is two banks, `<set>_off` (22888 + i) and `<set>_on` (22929 + i),
of 4 waves each: 16-bit mono PCM, 44.1 kHz, about 0.8-1.1 s, each looped
(the loop region in the wave entry). Wave k is layer k, recorded at about
1000, 3000, 5000 and 7000 rpm (S4_5, an L4: firing frequencies of about 32,
102, 162 and 230 Hz).

The `_off` bank is the base and always plays; the `_on` bank is mixed in by
rpm and throttle. The `_off` waves have almost nothing above 2 kHz. In the
named sets (AE86_RED, CELESIOR, JZA80 ...) each `_off` wave is the same take
as its `_on` wave (same length and loop, correlated at a 1-2 ms lag): a
second mic or a heavy low-pass. The generic sets use separate takes. The
generic family names follow the spec's engine types: OP = H4, RO = rotary,
S4 = L4, S6 = L6, V6 = V6; there is no V8 family.

#### The curve blocks (`0x825F3350`-`0x826059FF`)

One 1640-byte block a set, 0x668 apart:

| Offset | What |
|---|---|
| +0 | u32, 65-127: the set's volume, / 128 |
| +4 | The `_on` bank's layers, then a -1 tag |
| +824 | The `_off` bank's layers, then a -1 tag |

A layer is 136 bytes: +0 a tag, 60-63 (layer 0-3); +4 the pitch range
(1600 = 1 octave, 2133, 3200 = 2); +8 the volume curve, up to 8 (x, volume)
float pairs ended by x = -1.0; +72 the pitch curve, the same. x is rpm
scaled to the car's maximum, 0 to 8000. Pitch 8191 is the recorded pitch;
each pitch curve passes it at its layer's recording point (1000, 3000,
5000, 7000; CELESIOR, CROWN_A and V36_SKYLINE have layer 3 at 6000, OP_2-OP_5
layer 0 at 0).

#### Which set a car gets

All in code; nothing comes from the car specs but the car id.

1. The car id at car+12: the index of its car spec record (0 RX7 ... 71
   WON06).
2. `sub_82159880` (from `Car::TickUpdate` through `sub_8215A0E0`) builds the
   car's set-up at car+16: its kind, its **sound record** from
   `sub_82158AD0(car id)` (a switch, the byte table at `0x82009678`), and
   (the player) its engine stage, car+1652.
3. `SceneModel::SetUp` (`sub_820DB0C8`, `src/game/scene_models.cpp`) picks
   the record and tier: traffic record 47 tier 0; race cars their record,
   with a record under 18 tiered by the engine stage (table at
   `0x820050F8`: stage 1-3 tier 0, 4-5 tier 1, 6-7 tier 2, 8-9 tier 3, 10
   tier 4, the same steps where the rev limit rises), else tier 0.
4. The record table at `0x826062A0` (50 records of 16 bytes: +0 a list of
   curve block pointers, one a tier; +4 the entries + 1; +8 the `_on` bank
   ids; +12 the `_off` bank ids) gives the banks and the curve block
   (`sub_8210CEE8` stores the tier's halves in the car audio object, +496
   and +500 the `_on` half, +412 and +416 the `_off` half).

| Id | Car | Engine | Record | Sets (tier 0 > 4) |
|---|---|---|---|---|
| 0 | RX7 | RO | 0 | FC3S, RO_2, RO_3, RO_4, RO_5 |
| 1 | RX8 | RO | 1 | RX8, RO_1, RO_2, RO_3 |
| 2 | CON_X | L4 | 18 | S4_5 |
| 3 | ECLI | V6 | 19 | V36_SKYLINE |
| 4 | EVO9 | L4 | 2 | S4_1-S4_5 |
| 5 | N180 | L4 | 4 | S13_TUNE, S4_1-S4_4 |
| 6 | CIMA | V8 | 3 | V6_1-V6_5 |
| 7 | Z33 | V6 | 10 | V6_1-V6_5 |
| 8 | Z32 | V6 | 9 | V6_1-V6_5 |
| 9 | S30 | L6 | 21 | V6_5 |
| 10 | SIL15 | L4 | 5 | S16_WHITE, S16, S4_2-S4_4 |
| 11 | SKY35 | V6 | 8 | V6_1-V6_4, V36_SKYLINE |
| 12 | SKY34 | L6 | 7 | S6_2, S6_3, S6_5, R32_TUNE, R32 |
| 13 | SKY32 | L6 | 6 | S6_2, S6_3, S6_5, R32_TUNE, R32 |
| 14 | IMP_GDB | H4 | 12 | IMP_NORM, OP_3, OP_4, OP_5, IMP_TUNE |
| 15 | IMP_GC8 | H4 | 11 | IMP_NORM, OP_3, OP_4, OP_5, IMP_TUNE |
| 16 | ARISTO | L6 | 13 | V6_1-V6_5 |
| 17 | CEL | V8 | 14 | CELESIOR, V6_2-V6_5 |
| 18 | L86 | L4 | 20 | AE86_RED |
| 19 | CROWN | V6 | 15 | CROWN_A, V6_1-V6_4 |
| 20 | T86 | L4 | 22 | AE86_RED |
| 21 | SUPRA80 | L6 | 17 | S6_1-S6_4, JZA80 |
| 22 | SUPRA70 | L6 | 16 | S6_1-S6_4, JZA80 |
| 23-34 | BOSS00-BOSS11 | | 23-34 | S6_5, JZA80, IMP_TUNE, IMP_TUNE, RO_5, RX8, JZA70_SOARA x3, V6_5, RX8, RO_5 |
| 35-46 | BOSS12-BOSS23 | | 35 | S4_5 |
| 47-50 | LEAD01, 02, 04, 06 | | 41-44 | AE86_RED, AE86_RED, V36_SKYLINE, S4_5 |
| 51-54 | WON01-WON04 | | 36-39 | RX8, V6_5, AE86_RED, V36_SKYLINE |
| 55-70 | Traffic (MK100 ... QUON) | | road cars' records | record 47 (S4 family) in play |
| 71 | WON06 | V8 | 40 | S6_5 |

Records 45-49 are the generic families (OP, RO, S4, S6, V6); only 47 is
reached.

#### The car audio object (`sub_8210FFA0`, the car at +400)

| Object offset | Function | Sound | Driven by |
|---|---|---|---|
| | `sub_8210E4D8` | 3D (X3DAudio) | The camera and the car; DSP settings at +176 (Doppler +204) |
| +408 | `sub_8210E958` | The engine | rpm, throttle |
| +652 | `sub_8210EAB0` | `car_se` 1, two looped voices | Tire slip (`sub_820C00C8`, `sub_820C0148`) |
| +584 | `sub_8210FF18` | `car_se` 9-12 | Collisions (`sub_820B7B30`, `Contact::Strength`) |
| +952 | `sub_8210F998` | `car_se` 4 | car+2944 (turbo whine, probably) |
| +1136 | `sub_8210F538` | `car_se` 17 | The pass-by flag +1260 (set by the 3D step) |
| +736 * | `sub_8210F0E0` | `car_se` 5 | car+2948, car+2952, x 0.6/0.75/1.0 by the engine stage: the blow-off |
| +840 * | `sub_8210F1D8` | `car_se` 8 | car+2960, car+2504 (a shift or backfire, probably) |
| +888 * | `sub_8210F390` | `car_se` 0 (looped) | car+2424: fades in and out, fixed pitch |
| +792 * | `sub_8210DEB8` | `car_se` 2 (looped) | Speed (`Vehicle::GetSpeedKmh`): road noise |
| +1016 * | `sub_8210F260` | `car_se` 6 | Off-road: once when a wheel reaches a slow surface above 50 km/h |
| +1072 * | `sub_8210F5C8` | `car_se` 13-15 (looped) | The horn, with Doppler |

\* The player's car only (car+6148 & 0x81).

#### The engine (`sub_8210E958`)

- x = rpm (`sub_820BFF78`) / the car's maximum (`[[car+272]+1280]`) x 8000,
  at most 8000, so the curves fit every rev limit.
- Throttle: car+288, or car+284 when car+2252 is -1, or 0 while shifting
  (car+2248, or car+2268 > 0 with car+2256 0); smoothed by 0.25 a tick.
- The `_off` bank at gain 1.0; the `_on` bank at (x / 8000) x (0.3 + 0.7 x
  throttle).
- A layer's volume = the set's volume / 128 x its curve(x) x the bank's gain
  x the car gain (+1252) x 0.4, started once above 0; its pitch in octaves
  = (curve(x) - 8191) / 8192 x (range / 1600), plus the Doppler.
- The output levels: X3DAudio's matrix x the effects level; in the
  cockpit view (camera mode 1, `[[0x826B29C8]]+1860`) the player's car is
  played centered on all six channels at 0.4 x the effects level.

## Volumes

| Function | Name | What |
|---|---|---|
| `sub_821B80C8` | `SoundOptions::SetEffectsVolume` | r3 = the setting 0-15: 0 gives 0.0, 15 gives 1.0, else setting / 15. Sets XACT category `Default` through the audio object `[0x826B5960]` (slots 29 and 30, +116 the category lookup and +120 the volume) and keeps the value at `0x82606BC0` and `0x82606BC4`. |
| `sub_821B8198` | `SoundOptions::SetMusicVolume` | The same for category `Music`; keeps the value at `0x82606B74`. |

The menus that call them are in `docs/menus.md`, "Volumes".

The game never calls them when a save loads at the title (only `Settings::Read`,
the options sound page and the pause menus do), so after a boot the music
and effects played at full volume until Options was opened. With
`apply_saved_volumes` (on by default) the title's load (`LoadWait`, page 7,
`game/save_screen.cpp`) calls both with the save's bytes (+29 effects, +28
music) right after copying the save into player 0's. The options screen's
load already applies them through `Settings::Reload`.

| Global | What | Written by |
|---|---|---|
| `0x82606BC4` | The effects option's gain | `SoundOptions::SetEffectsVolume` |
| `0x82606BC0` | The effects level now (the cars) | The same; set back from `0x82606BC4` by the race handlers; x 0 when a battle ends |
| `0x82606B74` | The music level now | `SoundOptions::SetMusicVolume`, the fades |
| `0x82606BBC` | The music level saved before a fade | The race handlers |
| `0x826B5964` | The music fading (a byte) | The race handlers |

The options also set the XACT categories: the effects option `Default`,
the music option `Music` (slot 30). A setting 0-15 is the gain setting /
15. Nothing sets `Global`.

## SBX's cue runtime

`--native_audio_runtime` (Overrides > Audio, off by default; read when the
engine is made): SBX's own player for the part of XACT the game uses
(`src/audio/cues/`, the game's side in `src/game/xact_runtime.cpp`). With
it on, XACTCreateEngine hands the game SBX's engine and XACT's engine is
never made: every bank the game makes (`SB_SYSTEM_SE`, `BGM_SYSTEM`, the
`bgm_tmp_NN` pairs) is SBX's. Step 1 of "Replacing it" below.

- **Files.** `xact_files.*` reads the XGS, XSB and XWB in place, at the
  offsets XACT reads (version 37): categories (+23, 10 bytes: +6 parent, +8
  volume byte, +9 flags, bit 1 public), cues (+26 simple, 5 bytes; +30
  complex, 15 bytes; both start with the flags and the sound's offset), cue
  and category names through XACT's name hash (`sub_825A51F8`), wave bank
  names (+50), the bank's name (+74), wave entries (40 bytes). Every volume
  byte goes through XACT's gain table at `0x82072258`.
- **Cues and sounds** as XACT prepares them (`sub_825ABF90`): the cue
  record's flags pick the class (bit 1 interactive, bit 0 complex; a
  complex-class cue with bit 2 names its sound, else +1 is a variation
  table). A simple sound (`sub_825B1F00`) is one track with one play-wave
  event of its own (type 1, time 0, loop count 0, the sound's wave). A
  complex sound (`sub_825B1BD8`): +9 the track count, the tracks at +10, 5
  bytes each (+0 the volume byte, +1 the event list). An event list (the
  bank's iterator, `sub_825AD238`/`sub_825AD2A0`): a count byte, then the
  events; each starts with a word (bits 0-4 the type, 5-28 the time in ms,
  bit 29 no previous event, else +6 its index) and has its type's length (0:
  8, 1: 12, 2: 16, 3: 16 + 5n, 4: 19, 5: 23, 6: 23 + 5n, 7, 8: 22, 9: 11,
  10: 45, 11: 49 + 6n, 12: 42, 13: 18, 14: 13, 15: 22, 16, 17: 26, 18: 15,
  19: 11, 20: 15 + 6n; n a halfword at +10, +17, +43, +9). The event
  factory (`sub_825B5EA8`) makes play-wave events for types 1, 2, 4, 5
  (`sub_825BD888`: +8 the wave, +10 the sound bank's wave bank, +11 the
  loop count, 255 forever), wave variations for 3 and 6, then pitch (7,
  16), volume (8, 17), marker (9, 18) and the rest. The track keeps the
  last event of types 1-6 as its wave event (`sub_825BAEF8`, the track's
  +36): the cue properties read it.
- **What it plays:** play-wave events (types 1, 2, 4, 5), each from its
  time on, looping as its loop count and the wave's loop region say. The
  game's banks have nothing else (every cue one sound, one track, one
  play-wave event). Interactive cues, variation tables, RPC or DSP data and
  other events aren't played: a bank with any still loads, the log names
  them once ("audio runtime: sound bank ... has ...: not played"), and those
  parts are silent with their cues' states as if played.
- **Wave banks.** Found by name among the wave banks made, in the order made,
  and kept once found (`sub_825AC560`, `sub_825A58F0`). No wave bank of that
  name: Prepare answers 0x8AC70013 and no cue is made, as XACT's play-wave
  event's prepare does (`sub_825BDC28`); a wave index past the bank's end
  0x8AC7000D (`sub_825B4420`).
- **Loops.** PCM: the entry's +16 and +20 are the loop start and length in
  samples (both 0: the whole wave, `sub_825AD7E8`); the wave plays to the
  loop's end, loops back `count` more times (255 forever), then plays on to
  its end. XMA: +16 is the loop start's bit offset, +20 the loop end's bit
  offset in bits 4-31, `(w >> 2) & 3` the last frame's subframe field and
  `(w & 3) + 1` the start's subframe skip (`sub_825B20C0`); XAudio hands
  them to SBX's XMA layer's SetLoopData (`sub_82445F80`, through
  `sub_82453C98`) only when the loop count isn't 0, and never a start point
  for the first stream. The runtime hands `xma::Stream::SetLoop` the same.
- **Handles.** SBX's engine, wave banks, sound banks and cues are 8-byte
  guest blocks (XMemAlloc) carrying XACT's vtables (`0x820721A0`,
  `0x82072938`, `0x820728D8`, `0x82072748`), so the game's virtual calls
  reach its overrides; any other object runs XACT's function. XACTCreateEngine
  hands out the one engine again without a new reference, as XACT does;
  Release frees everything the runtime still holds with the last reference.
- **States** change where XACT's do: Prepare gives prepared at once (every
  wave is in memory), Play playing, Stop stopping; stopped at the next
  output frame after every event's last sample (XACT: its per-frame update,
  the processing callback `sub_825A57E0` on XAudio's mixer). DoWork has
  nothing to do for SBX's engine (no notifications; XACT's DoWork frees
  destroyed objects and polls streaming waves, neither of which the game's
  banks have). The cue properties call (slot 15, `sub_825AAF28`) writes the
  same 14 bytes: the sound's category and priority, then over the tracks:
  the first track's wave index and length in ms, the most channels and the
  most loops of any track's wave event, the track count.
- **Categories** as XACT's engine: GetCategory -1 (sign-extended) without
  settings, for a name that isn't there or a category that isn't public;
  SetVolume the volume byte's gain times the game's value (0x8AC7000B for a
  category that isn't public); Pause (`sub_825A65C8`) pauses or resumes each
  cue then made whose sound is in the category or under it, unless it has
  stopped (`sub_825AA218`) or started stopping (`sub_825AFC20`). XACT keeps
  no pause on the category itself: a cue prepared later isn't paused. A
  paused cue holds its voices and its events' times.
- **Volume** of a voice (`sub_825B0AF8`, `sub_825B5208`): the category's
  volume times its parents' (`sub_825A5A68`), times the sound's volume
  byte's gain, times the track's (at least 0; a simple sound's track 1.0).
  A change moves over one output frame (256 samples), as XAudio ramps a
  voice's volume.
- **Mix.** The voices are added to XAudio's frame in
  `AudioRenderDriver::Submit` (`native_audio.cpp`), each resampled to 48
  kHz. `--audio_cue_resampler`: `console` (the default) as XAudio's mixer
  does it (its kernels at `0x82459A08`-`0x8245D950`): linear between two
  input frames, the position in 32.32 fixed point stepped by the frequency
  ratio as a float, the fraction's top 31 bits as the weight; `sinc` a
  Kaiser-windowed sinc (32 taps). The console's linear resampling is
  audibly different from a sinc at the top (a 15 kHz tone comes out about
  3 dB lower and with images; the host test), so the default matches the
  console. Stereo waves go to front left and right; mono ones by
  `--audio_cue_mono_levels` (six levels, front left and right at 1.0 until
  measured: XACT gives a mono wave the front center's speaker mask,
  `sub_825AEF78`, and what XAudio's mixer makes of it is to be measured,
  `tools/audio_ab.py mono`).
- **Custom music** (`docs/custom_music.md`): a stereo XMA wave starting
  (the music) asks `custom_music::TakeTrack` at Prepare, as XAudio's XMA
  voice did at its start, and plays the track it gets in the wave's place
  (shuffle's next track chained the same way, the game's loop count handed
  over when it isn't 0).
- **Exact:** what the game reads back: each call's answer, the cue states and
  the call or frame each changes at, the properties record, names to
  indices, the category volumes and pause flags, the bank's in-use state.
  **Close:** the mix: the event times (XACT counts milliseconds of its tick
  count, the runtime output frames), the summing order, the mono routing
  until measured.

### Comparing (A/B)

- `--audio_record=FILE.wav` (Logging > Audio; read at start-up) writes the
  audio output, every frame from start-up to exit, as a 6-channel 32-bit
  float 48 kHz WAV (the header's sizes are written every second, so a run
  ended any way leaves a readable file), with the runtime on or off.
- `--log_cues` (Logging > Audio) logs every Prepare (the bank's name and
  the cue's index, its answer), Play, Stop and Destroy and every change of
  the state the game reads back through GetState, with the tick and the
  milliseconds since start, from XACT (off) or SBX's runtime (on) alike;
  with the runtime on, also each change on the audio thread with its output
  frame. The same scene played both ways must show the same sequence per
  cue; the tick of a change on the audio thread may differ by one.
- `sbx_pc/tools/audio_ab.py compare OFF.wav ON.wav`: aligns the two
  recordings and prints each channel's level, the difference, a null (the
  residual against OFF), third-octave bands and the largest 100 ms level
  difference. `audio_ab.py mono OFF.wav REF.wav` measures XACT's routing
  of a mono cue against a reference recorded with
  `--audio_cue_mono_levels=1,0,0,0,0,0` and prints the setting's value.

## SBX's car voices

`--native_audio_cars` (Overrides > Audio, off by default; read once, at
start-up): the cars' XAudio voices on SBX's own mixer
(`src/audio/voices/voice_mixer.*`; the game's side in
`src/game/car_voices.cpp`) with the submix's reverb ported exactly
(`src/audio/voices/reverb.*`). Positional audio (X3DAudio) is native code on
its own setting, `--native_positional_audio` (Overrides > Audio, on by
default; `src/game/positional_audio.*`). Step 2 of "Replacing it" below.

- **Whose voices.** The cars' submix (made into `[0x826B5924]`) is SBX's,
  and so is every source voice that sends to it (the car sounds' AddVoice,
  `sub_8210D1D8`). Any other voice (XACT's with `--native_audio_runtime` off,
  voice chat's with `--native_voice` off) stays XAudio's: each of the 11
  voice calls (`0x82443670` create source, `0x824436D0` create submix,
  `0x82442FB8` submit, `0x82443070` start, `0x824430B8` stop, `0x82442D80`
  release, `0x82442F08` state, `0x824431D0` volume, `0x82443248` pitch,
  `0x82442EB0` output levels, `0x82442DE8` effect parameters) answers for
  SBX's voices and runs XAudio's function for the rest. The game holds a
  16-byte guest block (XMemAlloc) as each voice's handle.
- **XAudio not started.** With `--native_audio_runtime` and `--native_voice`
  on too, nothing else can make an XAudio voice, so `XAudioInitialize`
  (`0x82443668`) doesn't start XAudio (no engine, no mixer thread, no effect
  tables) and SBX's output opens a client of its own whose every frame starts
  silent and gets the cue runtime's and the cars' voices
  (`native_audio::StartHostOutput`). Otherwise XAudio mixes as before and the
  cars' voices are added to its frame (`audio::cues::MixIntoGameFrame`).
- **The records** the car code hands XAudio (`src/game/car_voices.h`): a
  source voice's set-up (the wave format at +0, its XAudio voice category at
  +56, the outputs at +72); an output list (a count byte, then 8-byte
  entries: the voice sent to, 0 the master, and a matrix); a matrix (a count
  byte, then 8-byte entries: input channel, output channel, level); a buffer
  (+0 the data, +4 its bytes, +8 the loop count, 0 none and `0xFFFFFFFF`
  forever, +12 the loop start and +16 its length in bytes, as the wave banks'
  entries hold them; XAudio takes a
  count past 255 as forever); SetOutputs' list (a count byte, then entries of
  an output's index and a list of level changes, each a matrix entry's
  index and its new level).
- **The car submix's routing**, as `CarSounds::Init` builds it: one input
  channel at 48 kHz (the set-up's +1; its +9, 6, is the most channels its
  outputs carry), one effect (XAudio's reverb, effect 3), and one output, to
  the master, each of the effect's six channels to itself at 0.2 and the
  center at 0.0 (the six 1.0 entries on Init's frame at +160 are never
  pointed to). Each source voice sends to the master through the 3D step's
  matrix (X3DAudio's levels times the effects level) and to the submix at
  the reverb level; XAudio mixes only the matrix entries whose output channel
  the destination has (`sub_8244DD08`), so the submix gets entry 0 alone.
- **The presets**: SetEffectParameters (r5 the parameter, r7 its data) with
  parameter 1 and a record `{address, 48}` of an I3DL2 preset: `0x826065C0`
  (the open road, Room -10000 mB) and `0x82606680` (the tunnel), switched by
  the car update (`sub_8210FFA0`) as the course's flag (+5314 bit 1) changes.
  The effect copies it and takes it at its next block. Parameter 2 is the
  wet level (a float, 0 to 1); parameter 0, the effect's own settings, isn't
  used by the game (SBX answers it 0x80070057).
- **What XAudio does, as read from SBX's code** (the mixer follows it):
  - Frequency ratio (`0x82453470`): 2 to the power of the octaves (`pow`),
    kept as a float; each channel's converter rate is the wave's rate times
    it, truncated to whole Hz, and its step that over 48000
    (`sub_82457640`), linearly interpolated.
  - Volume (`0x82453378`): the voice's volume times XAudio's category volume
    for the set-up's category (`sub_82447308`; the car voices' category is 0:
    the system's volume, taken as 1.0), moved over a frame; on a voice's
    first frame at once.
  - Matrix levels (`XAudioMatrix::SetLevels`, `sub_8244DA58`): a level change
    sets the entry's target; while the voice isn't playing the current level
    too. Each frame mixes every entry from its current level to its target
    in the vector unit's four-lane ramp (`sub_8244DD08`, `sub_8244DBE0`), then
    the current level is the target. SBX's `MixRamp` is the same arithmetic
    (products rounded then summed, denormals flushed) and matches the
    recompiled kernel bit for bit (A2's host test).
  - States (what the car code reads, bit 0 playing and bit 2 "finished"):
    Start sets playing; Stop (not at once) marks the voice stopping (bits
    0 and 2) and sets its tail, the most of its codec's and effects' tails
    (`sub_8244F990`; a source voice's PCM codec answers 10 passes,
    `sub_8244E740`, the halfword at `0x82048810`). Each pass the voice runs
    on, the codec halves its volume (`sub_82454798`: the target 0.5 times
    the last, 0 at the tenth, each reached over the pass); the pass after
    the tail stops it at once and mixes nothing (`sub_8244F6F8`), clearing
    both bits. A buffer played to its end leaves the voice stopped with bit
    2 kept (the car code's sign to destroy a finished one-shot).
- **The reverb** (`src/audio/voices/reverb.*`, ported exactly: bit for bit
  with the recompiled effect, every output sample and every word of its
  state, A3's host test). XAudio's I3DL2 effect: the effect object
  (`sub_8244CEC8` set-up, `sub_8244CCD8` process, `sub_8244CB10` the
  parameter changes then the core, `sub_82449938` set parameters), its
  core (`sub_824518C0` set-up, `sub_8244B440` a block, its parts
  `sub_82449DA8`-`sub_8244AED0`) and the conversion (`sub_82452750`,
  `sub_82452490` the preset into settings, `sub_82450A78` the settings into
  the parts, `sub_82450618` a low-pass's coefficients, `sub_82456570` the
  nearest prime). About 5,000 lines of the generated code: all scalar but
  the final mix. (The kernels at `0x8245E110`-`0x82464778` and the tables at
  `0x82049EC0`/`0x82049EFC` are the sample-rate converter's, not the
  reverb's.)
  - One or two inputs (one feeds both sides), 256 samples a block at 48
    kHz; out the front and back pairs of a 5.1 frame (XAudio clears the
    effect's output first, so the center and LFE stay silent).
  - Each input: a delay crossfading to a new length over about 5000 samples
    (the reflections delay), a two-pole low-pass (the high-frequency
    reference and the room's levels), a tapped delay and a 128-sample
    allpass, a long tapped delay and two allpasses, two reverb taps. The
    early mix crosses the sides' taps at the reflections level; the late
    loop (four branches of allpasses, shelves, dampings and four delays of
    about 1,400-3,800 samples, a sample at a time) takes the reverb taps;
    its outputs pass two allpasses each, the back pair a crossfading delay
    too; the wet level (1.0 unless parameter 2 sets it) mixes the front pair
    with the dry input (`(1 - wet) * dry + wet * reverb`, the vector unit's
    flush to zero) and sets the back pair at twice the wet level.
  - Lengths are primes (the library's table: 1 and the primes below 10000)
    scaled by the size (100%) and the density; the loop's decay per pass is
    `10^(-3 * loop length / (rate * decay time))`; the levels are
    `10^(dB/20)`. The math is the game's C runtime (`pow`, `log10`, `cos`),
    on the thread that mixes: the effect converts a new preset at its next
    block, as XAudio does.
  - The final mix reads the game's vector of ones at `0x8263D280` (writable
    data) each block.
  - The open road's preset (Room -10000 mB) makes the reverb close to
    silent: XAudio's effect is wet-only at the default wet level, so the
    dry sound reaches the master only through the voices' own sends.
- **Positional audio** (`0x82464B20` initialize, `0x82465CB8` calculate):
  ported step by step (the distance, the emitter angle, the curves with the
  library's defaults, the cone, the speaker matrix with the channels turned
  about the emitter's top and panned by tangent between the nearest
  speakers, the delays, the Doppler factor), in the library's float and
  double order; the C runtime's sin, cos, tan, atan2 and acos are SBX's
  native ones. A matrix for a speaker count other than 2 or 6 runs the
  library's (it reads its speaker angles from address 0).

What to play to compare (`--native_audio_cars` off, then on, with
`--audio_record` and `tools/audio_ab.py compare`): the engine from idle to
the rev limit in each view (the cockpit view plays the player's car centered
at 0.4), tire squeal, impacts and a scrape, a tunnel and the garage (the
reverb's tail in the back pair), the parking area, traffic passing (the
pass-by and the Doppler).

## Replacing it

The seams, in the order that keeps the game running at each step:

1. **A cue player of our own behind `AudioManager`** (in progress: SBX's
   cue runtime above, under XACT's interfaces until the cut). The game only uses
   slots 4-8, 10, 13, 14 and 25-32 and the update; give them our own C++
   (bank slots that read the XSB and XWB above, one voice a playing cue in
   our mixer, XMA through `xma_stream`, the three categories with volume
   and pause, music looping on the wave's loop region). XACT and XLAudio
   then go unused, and custom music (`docs/custom_music.md`) moves from
   under XACT's voice to the bank slot.
2. **The cars** (SBX's car voices above): the car sounds' XAudio voices,
   the submix and its reverb on SBX's mixer, positional audio native.
3. **XAudio off**: nothing else makes a voice, so XAudio, X3DAudio and the
   SDK's XMA path go unused and the render driver is our mixer's only
   output.

The game's own sound logic (banks, cues, fades, pause, the race messages)
only talks to the slots in step 1, so it keeps working unchanged.

## Not known yet

- The menu effects' labels (from listening, or a log of `MenuSound::Play`
  with the screen).
- The messages' and states' names above (from the moves only).
- Game modes 3, 6-12 and play modes 2 and 6.
- What `sub_821192F8`'s app events 5 and 6 are.
- Replays: whether their cars play engine sounds as in a race.
