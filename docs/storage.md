# Storage devices

The game saves to a storage device it picks through the system's device
selector, as on the console. SBX answers those calls itself
(`src/game/content_packages.cpp`, `--native_files`); which devices there are,
which one the selector picks and where a device's content lives come from a
storage back-end (`src/system/storage/`), the way online play has one
(`docs/online.md`).

Back-ends (`storage_backend` in `sbx.toml`, kept on the PC, restart):

- `hdd` (default, and the only one so far): one hard drive. The selector
  picks it at once with no UI; its content is the save folder, in the layout
  SBX has always written (below), so existing saves stay where they are. The
  disc is listed too (id 2, type 4) and holds no content.

An unknown name logs a warning and runs `hdd`.

## The interface

`sbx::storage::StorageDevices` (`src/system/storage/storage_devices.h`):

- `List()`: the devices connected now: id (never 0), kind (hard drive,
  memory unit, USB, disc), name (UTF-16, the record keeps 27 characters),
  total and free bytes.
- `Select(request)`: the device selector (`XShowDeviceSelectorUI`'s user,
  content type, flags and bytes wanted): the device chosen, or 0 when the
  player cancelled. Answered at once.
- `ContentFolder(id)`: the folder a device's content is under; empty for a
  device that holds none (the disc) or isn't connected.

`Devices()` makes the configured back-end on first use; `FindDevice(id)`
looks a device up in its list. A back-end only answers these; the console's
records, results and overlapped completion stay in
`content_packages.cpp`, so every back-end gets them right the same way.

## The calls that go through it

The game reaches the system's content calls only through its own thunks,
which SBX overrides (`content_packages.cpp`); the XAM imports behind them are
never reached (those the game imports stop it with a log line,
`src/guest/kernel/system_imports.cpp`).

| Call (thunk) | Answer |
|---|---|
| `XShowDeviceSelectorUI` (`sub_82292D20`) | `Select`: the device written, the overlapped record finished at once (0, or 1223 `ERROR_CANCELLED` with the device 0); 997 returned |
| `XContentGetDeviceData` (`sub_82293658`) | The device's record (80 bytes: id, type, total, free, name); 1167 `ERROR_DEVICE_NOT_CONNECTED` for an id not in `List()` (0 included) |
| `XContentCreateEnumerator` (`sub_82293650`) | The packages of the device's `ContentFolder`, or every device's for device 0; each record carries the device it was found on. An unknown device is `E_INVALIDARG` |
| `XContentCreate`, `XContentDelete`, `XContentSetThumbnail`, `XContentGetCreator` | The package in the record's device's `ContentFolder`; a device with none is 1167 |
| `XContentClose`, `XEnumerate` | By root name and handle; no device involved |

The game's side (`src/game/save_interface.cpp`): SaveSlot::ShowDeviceSelector
(`sub_820A4B80`) asks for a device for content type 1 (saved games) with the
save devices' flags and 0 bytes wanted; WaitDeviceSelector (`sub_820A4AE0`)
polls the record, then reads the device's free bytes through
`XContentGetDeviceData` (0 when cancelled) and starts the enumeration.
SaveSlot::Create (`sub_820A4E78`) checks the free bytes against
`XContentCalculateSize` before opening for a load. On
`XN_SYS_STORAGEDEVICESCHANGED` (notification 0x0B) the game re-checks its
device (`CheckDevice`, `src/game/system_events.cpp`) and forgets it when
`XContentGetDeviceData` fails, then asks the selector again.

## The layout

On the console each device has a `Content` folder:
`Content/<XUID, 16 hex>/<title id, 8 hex>/<content type, 8 hex>/<file name>`,
the file an STFS package. Marketplace content (type 2) is shared by every
profile, under XUID 0. SBX keeps each package as a folder of its files (the
layout the SDK's content manager used, so older saves keep loading):

```
<device folder>/<XUID>/474507D1/<content type>/<file name>/              the package's files
<device folder>/<XUID>/474507D1/<content type>/<file name>/__thumbnail.png
<device folder>/<XUID>/474507D1/Headers/<content type>/<file name>.header  its 328-byte record
```

`<device folder>` is the console's `Content` folder. For `hdd` it is the
save folder (a profile's `saves/`, else the engine's user data folder,
`docs/game_data.md` "Saves"); the one local profile's XUID is
`B13EBABEBABEBABE`, so the save is
`<save folder>/B13EBABEBABEBABE/474507D1/00000001/<file name>/TXR_DATA_1`
(the game's `TXR360:\TXR_DATA_1`).

## Later back-ends

Not built. What they need:

**`folders`: folders as devices, with a picker.** The devices are the hard
drive (the save folder itself: existing content is the HDD's, so nothing
moves) plus each subfolder of the save folder whose name isn't a 16-hex XUID
folder (`0000000000000000` and the profiles' are the hard drive's content;
the launcher's first-start move also only takes 16-hex names), say `Memory
Unit/`, each a memory unit (type 2) with its name as the device name and
the content layout above inside it. Free bytes: the host drive's free
space, capped so the game's 32-bit size checks stay sane; total bytes the
cap. The selector:

- with one device that fits `bytes_wanted` and without
  `XCONTENTFLAG_FORCE_SHOW_UI` in the flags: that device at once, no UI (as
  the console does, and as `hdd` does);
- with two or more: an overlay picker (`renderer/overlay_system.cpp`, as the
  system dialogs are drawn), opened only when the game asks. Back or
  closing it is a cancel.

A picker can't answer at once, so `Select` would need a pending answer: the
front end leaves the record's result at 997, returns 997, and finishes the
record when the picker closes (device written first, then length, extended
error and result, then the event set: the game polls the result word,
WaitDeviceSelector). That completion happens off the game's thread, so it
can't queue a completion routine; the game passes none for the selector.
While the picker is up the system UI notification (0x09, data 1, then 0) goes
out as for the other system dialogs. A folder added or removed while running
posts `XN_SYS_STORAGEDEVICESCHANGED` (0x0B) through
`src/system/notifications.h`; the game then re-checks its device as above.

**Memory units, USB.** The same as `folders` with other places for the
device folders (a removable drive's `Content` folder, say). USB storage
shows to games as a memory unit (type 2). Device ids must stay the same
across starts for a device that's still there, since the game keeps its
device id.
