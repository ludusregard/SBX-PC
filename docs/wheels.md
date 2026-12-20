# Wheels

How the game's wheels work (numbers, records, models, the shop, ownership)
and the wheels milestone (after M7, the parts catalog: `docs/parts.md`).
Wheels are the one generic part kind: every car fits every wheel, so addon
wheels are every car's, not per car.

Sources: the native code in `sbx_pc/src/game` (file:line below),
`docs/parts.md` ("Fixed limits"), `docs/game_data.md` ("Car models").

## 1. How wheels work today

| What | Where |
|---|---|
| A wheel **number** per end in the set-up: `front_wheel` (+80), `rear_wheel` (+88), with an inch-up each (+84, +92) | `CarSetup` (`race_setup.h`); 0 is the car's own stock wheel |
| Numbers 1-178 are table 73's records (BUILD 73, 178 x 48 bytes, `SpecWheel`); 0 the spec's `stock_wheel` | `WheelOf` (`car_specs.cpp`), `ParamsGetWheel` |
| The shop lists them by **brand**: 17 brands, a number is `kFirst[brand] + index` | `WheelNumber` (`tuning_screen.cpp`), `SetWheelListEnd` (`tuning_pages.cpp`: each brand's last index), `wheel_prices[17][38]`, `wheel_owned[17][38]` (`car_makers.h`) |
| Owned: bit 189 + number of the save's shared owned bits (all 179 numbers; bits 368-388 unused) | `LoadOwnedParts` (`tuning_tables.cpp:871`), `StoreOwnedParts` (`tuning_menu_input.cpp:836`); prices 50 each |
| A record's **model** (+40, counted from 1 once loaded): one of 64 aftermarket models | `SpecWheel::model`; `first_wheel_of_model[100]` (`car_spec.h`) |
| A model's three files: texture `586 + 3i`, set a `587 + 3i`, set b `588 + 3i`, i = 36 + model (100 triplets, ids 586-885; i 0-35 the stock blocks' own) | `WheelsPickSetA`/`PickSetB` (`car_models.cpp`), `WheelsBlockDefault` |
| The garage stand's preview: the number's model from its own table | `kWheelModels[179]` (`stand_models.cpp:496`), `SetWheel` (number clamped to 178) |
| Physics: a wheel off stock takes 3 kg off its axle and adds the inch-up (front's mass, as the game has it); tire size by `InchUp` | `TuneWheels` (`vehicle_setup.cpp`), `Tire::InchUp` (`car_specs.cpp`) |
| Inch-ups a car allows | `kInchUps[23]` (`tuning_menu_pages.cpp:223`) |
| Traffic cars: wheel 20 + their record's word | `WheelsPickSetB` |

What's fixed: 179 numbers, 178 records, 64 models (100 file triplets), 38
a brand, 200 owned bits, the stand's 179-entry model table.

## 2. Addon wheels (the milestone)

### Format

A package names a wheels file in `MOD.xml` (`<Wheels Path="WHEELS.xml"/>`):

```xml
<Wheels>
  <Wheel Key="TE37_18" Brand="3" From="12" Gameplay="false" Price="flat:1200">
    <Model Set="T" Path="WHEELS/te37_tex.bin"/>
    <Model Set="A" Path="WHEELS/te37_a.bin"/>
    <Model Set="B" Path="WHEELS/te37_b.bin"/>
  </Wheel>
</Wheels>
```

- `Key`: unique; `Brand` 1-16 (the shop's list it goes in; 0 is the car's own wheel); `From` 1-178
  (the stock wheel whose record it uses); `Gameplay` declared (a wheel's
  physics are the From wheel's: the 3 kg and the inch-up).
- Its three files are new files `WHEELS/<key>/T`, `A`, `B`, in a stock
  wheel model's formats.

### Numbers and models (assigned at load)

- Number: 179 on, in package then key order (`launcher/part_addons.h`,
  kinds `front_wheel`/`rear_wheel`: the set-up words, filed under one
  key).
- Model: 64 on (one per addon wheel); its record is the From wheel's with
  that model. The model's files are its own, so nothing past the stock
  triplets is read.

### Built (step 1; not run in game)

- `WHEELS.xml` read and checked (`--validate-mods`, the Mods tab report).
- Every car's addon wheels in the parts catalog (`game/part_catalog.*`):
  `Car::Refresh` reads an addon number's From record (`WheelOf`) and gives
  it its own model; `WheelsPickSetA`/`PickSetB` serve the model's files;
  the stand's preview takes the From record and the addon model.
- Saves: an addon wheel number is the stock wheel (0) in the stock file and
  its key in the sidecar (the parts' entries, kinds `front_wheel` and
  `rear_wheel`); `CheckStockSave` checks wheel numbers are 0-178; a missing
  wheel's package: the stock wheel, the entry parked and listed. Replays the
  same.
- Tests: `TestWheelAddons` (format, numbers, sidecar).

### Built (step 2: the shop; not run in game)

- `game/tuning_addons.*`, "The wheel shop": a brand's addon wheels (brands
  1-16; brand 0 is the car's own wheel and takes none) are models after its
  stock ones, in number order, as many as its 38 entries hold (brand 1 has
  38 stock wheels: none); more are logged and left out.
- `WheelNumber` (`tuning_screen.cpp`) gives the addon number past the
  brand's stock models; `SetWheelListEnd` adds the brand's addon count, so
  the counter, the dots, the rows and the steps all take them.
- A brand of four models (only possible with addon wheels; no stock brand
  has four, and the original drew no rows for four) draws its rows as five
  or more (`FillPartRows`, `FillPartRowsLeft`, `FillPartRowsRight`).
- Prices (`SetPrices`): `Price` flat or a share of the car's value, else 50
  (every stock wheel's). On sale from the start (the wheels have no unlock
  flags).
- Owned (`LoadOwnedParts`, `StoreOwnedParts`): the stock owned wheel bits
  are the save's, so owned addon wheels are too: the sidecar files them
  under the save-wide slot (`launcher::parts::kSaveWideSlot`, 1000), no
  car. One whose package is gone is parked and listed ("the save's shared
  parts"), never deleted; the stock file never changes for them.
- Rows: the picture is the `From` wheel's (`PictureNumber`); the name
  (`SetPartName`) is `wheel.<key>.name` from the package's strings, else
  the `From` wheel's (1000 + From). The marks for the wheels on the car,
  equip, store and the stand's preview take the addon number as any.
- Tests: `TestWheelAddons` (brand 0 refused; save-wide owned: split, file
  round trip, merge, a missing package parked).

### Built (round 2; not run in game)

- **Brands as data:** SBX's engine table `WheelBrands` (17 rows: first
  number, count, logo, tab animation, name string, price; `game/tuning_data.h`)
  replaces WheelNumber's first numbers, SetWheelListEnd's last indexes,
  SetBrandLogo's logos, PlayGroupAnimation's tab animations, the brand
  list's names, TestAndSetWheelFlag's groups and SetPrices' 50. Stock rows:
  the numbers the code held.
- **512 a brand:** a brand lists up to `kBrandWheels` (512) wheels, stock
  first. The screen's tables hold 38 entries for each of the 17 stock
  brands; an entry past them (a model from 38, an addon brand's) is SBX's
  (`tuning_addons::PriceEntry`, `OwnedEntry`, `Owned`). The list's 38 dots
  stand for the list in proportion past 38 models (`UpdateListDots`).
- **Addon brands:** `<Brand Key [Logo]>` in WHEELS.xml; a wheel names it in
  `Brand`. Brands with a loading wheel follow the stock 17 (17 on, by package
  then key); the brand list steps through them (`LastBrand`). Name: the
  string `wheel_brand.<key>.name`, else its `Logo` brand's. Logo: `Logo` is
  either a DDS in the package (`Logo="LOGOS/mybrand.dds"`, the brand's own:
  added to the end of the tuning movie's textures, file 22546 pack 0,
  through the texture library's `Append` after its scan, told the game at
  the DDS's size; `part_catalog::AddBrandLogos`, `OwnLogoEntry`) or a stock
  brand 1-16 whose logo it shows. With neither, or when its own can't be
  added (the pack can't grow; logged), the logo is hidden. Tab animation:
  its stock `Logo` brand's, else brand 1's. A logo file that isn't in the
  package keeps the package off ("Checking a package" in modding.md).
- **Inch-ups as data:** `CarInchUps` (by car id, growable; an addon car gets
  its base car's row, or its own `<Row Table="CarInchUps" max_inch_up>`).
  The wheel physics' numbers are `TuningConstants`' (`wheel_mass_off`,
  `mass_per_inch`, `width_per_inch`, `offset_track`).
- **Parked owned wheels:** listed in the Mods tab (and the log) only, not the
  load notice; a fitted wheel whose package is gone still is in the notice.

### Next steps

1. `FirstWheelOfModel` (100 entries): only the rival builds read it, with
   stock wheels; rival builds by key would need it.
2. Online: a peer's addon wheel keys (until then a peer sees the stock
   wheel).
3. Record changes (`<Record>` fields of `SpecWheel`, colors) once its
   unknown words are worked out.
4. Brand logos of their own are in (play-test them: the logo's place and
   size on the brand page).
