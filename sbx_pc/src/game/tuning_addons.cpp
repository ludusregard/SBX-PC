// The tuning shop's addon part rows (see tuning_addons.h).

#include "game/tuning_addons.h"

#include "base/log.h"
#include "game/car_makers.h"
#include "game/part_catalog.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/tuning_data.h"
#include "game/tuning_screen.h"
#include "hooks/new_content.h"

#include <map>
#include <utility>

namespace game::tuning_addons {

namespace {

using launcher::parts::Kind;
using launcher::parts::PartDef;

// An item's choices the shop offers at most (the level and type cursors are
// bytes); past kPageRows its list scrolls.
constexpr uint32_t kMostChoices = 128;

struct ItemKind {
  int32_t category;
  uint32_t item;
  Kind kind;
};
// The items the shop offers addon parts on. Not yet: the differential (types
// by levels), the tires, the bonnet (a type and a choice). The wheels have
// their own lists ("The wheel shop" below).
constexpr ItemKind kItems[] = {
    {0, 0, Kind::kEngine},       {0, 1, Kind::kIntake},        {0, 2, Kind::kExhaust},     {0, 3, Kind::kNitrous},
    {1, 0, Kind::kTransmission}, {1, 1, Kind::kDrivetrain},    {1, 2, Kind::kSuspension},  {1, 3, Kind::kBrakes},
    {2, 0, Kind::kWeight},       {4, 0, Kind::kFrontBumper},   {4, 1, Kind::kSideSkirts},  {4, 2, Kind::kRearBumper},
    {4, 3, Kind::kRearSpoiler},  {4, 5, Kind::kMirrors},       {4, 6, Kind::kHeadlights},  {4, 7, Kind::kTailLights},
    {4, 8, Kind::kFenders},      {4, 9, Kind::kBodyKit},
};

const SavedCar& Garage(const TuningScreen* screen) { return TuningGarageCar(screen); }

int32_t CarId(const TuningScreen* screen) {
  return int32_t(uint32_t(reinterpret_cast<const Car*>(Garage(screen).car)->car_id));
}

const CarSetup& Setup(const TuningScreen* screen) { return reinterpret_cast<const Car*>(Garage(screen).car)->setup; }

uint32_t Slot(const TuningScreen* screen) {
  const uint32_t first = guest::AddressOf(&screen->save->garage.cars[0]);
  return (guest::AddressOf(&Garage(screen)) - first) / uint32_t(sizeof(SavedCar));
}

// The stock choice count of a kind's item, as LevelCount and TypeCount give it.
uint32_t StockCount(const TuningScreen* screen, Kind kind) {
  switch (kind) {
    case Kind::kEngine: return 10;
    case Kind::kRearSpoiler: return screen->has_sixth_type != 0 ? 6 : 5;
    case Kind::kBodyKit: return screen->has_third_type != 0 ? 3 : 2;
    default: return uint32_t(launcher::parts::Info(kind).menu);
  }
}

// A stock level's choice (the rear spoiler's sixth type moves its types).
uint32_t ChoiceOfStock(const TuningScreen* screen, Kind kind, int32_t level) {
  if (kind == Kind::kRearSpoiler && screen->has_sixth_type != 0) {
    return level == -1 ? 1 : level == 0 ? 0 : uint32_t(level + 1);
  }
  return uint32_t(level);
}

i32_be* CurrentField(TuningScreen* screen, Kind kind) {
  TuningPartTables& t = screen->parts;
  const uint32_t price_class = uint32_t(int32_t(t.price_class));
  switch (kind) {
    case Kind::kEngine: return &t.power_current[price_class];
    case Kind::kIntake: return &t.power_1_current[price_class];
    case Kind::kExhaust: return &t.power_2_current;
    case Kind::kNitrous: return &t.power_3_current;
    case Kind::kTransmission: return &t.train[0].current;
    case Kind::kDrivetrain: return &t.train[1].current;
    case Kind::kSuspension: return &t.train[2].current;
    case Kind::kBrakes: return &t.train_3_current;
    case Kind::kWeight: return &t.body.current;
    case Kind::kFrontBumper: return &t.aero[0].current;
    case Kind::kSideSkirts: return &t.aero[1].current;
    case Kind::kRearBumper: return &t.aero[2].current;
    case Kind::kRearSpoiler: return &t.aero_3.current;
    case Kind::kMirrors: return &t.aero_5_to_8[0].current;
    case Kind::kHeadlights: return &t.aero_5_to_8[1].current;
    case Kind::kTailLights: return &t.aero_5_to_8[2].current;
    case Kind::kFenders: return &t.aero_5_to_8[3].current;
    case Kind::kBodyKit: return &t.aero_9_current;
    default: return nullptr;
  }
}

std::vector<const PartDef*> Parts(const TuningScreen* screen, Kind kind) {
  std::vector<const PartDef*> parts = part_catalog::PartsOf(CarId(screen), kind);
  const uint32_t stock = StockCount(screen, kind);
  const uint32_t room = kMostChoices - stock;
  if (parts.size() > room) {
    SBX_LOG_WARN("parts: the shop shows {} of the car's {} {} parts (the list is full)", room, parts.size(),
                 launcher::parts::Info(kind).name);
    parts.resize(room);
  }
  return parts;
}

// The setup word of a kind on the garage car.
i32_be* LevelWord(TuningScreen* screen, Kind kind) {
  CarSetup& s = reinterpret_cast<Car*>(TuningGarageCar(screen).car)->setup;
  return reinterpret_cast<i32_be*>(reinterpret_cast<uint8_t*>(&s) + launcher::parts::Info(kind).setup_offset);
}

// The pick of the page the item is on: the level page's level, the type page's type.
uint32_t Pick(const TuningScreen* screen, Kind kind) {
  return launcher::parts::HasEffects(kind) ? uint32_t(screen->level) : uint32_t(screen->type);
}

}  // namespace

bool ScrollsLevels(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  if ((category == 0 && item == 0) || (category == 1 && item == 4)) {
    return true;
  }
  const bool whole = (category == 0 && item >= 1 && item <= 3) || (category == 1 && item <= 3) || category == 2;
  return whole && screen->level_count > kPageRows;
}

bool ScrollsTypes(const TuningScreen* screen) { return screen->category == 4 && screen->type_count > kPageRows; }

std::optional<Kind> KindOf(const TuningScreen* screen) {
  if (part_catalog::Empty()) {
    return std::nullopt;
  }
  for (const ItemKind& i : kItems) {
    if (i.category == int32_t(screen->category) && i.item == uint32_t(screen->item)) {
      return i.kind;
    }
  }
  return std::nullopt;
}

std::vector<const PartDef*> PartsOf(const TuningScreen* screen) {
  const std::optional<Kind> kind = KindOf(screen);
  return kind ? Parts(screen, *kind) : std::vector<const PartDef*>{};
}

const PartDef* PartOfChoice(const TuningScreen* screen, uint32_t choice) {
  const std::optional<Kind> kind = KindOf(screen);
  if (!kind) {
    return nullptr;
  }
  const uint32_t stock = StockCount(screen, *kind);
  if (choice < stock) {
    return nullptr;
  }
  const std::vector<const PartDef*> parts = Parts(screen, *kind);
  return choice - stock < parts.size() ? parts[choice - stock] : nullptr;
}

std::optional<int32_t> Price(TuningScreen* screen) {
  const std::optional<Kind> kind = KindOf(screen);
  if (!kind) {
    return std::nullopt;
  }
  const PartDef* part = PartOfChoice(screen, Pick(screen, *kind));
  if (!part) {
    return std::nullopt;
  }
  // The From level's price, as a share of the car's value, unless the part gives its own.
  const int32_t value = Garage(screen).value;
  double share = 0;
  if (!part->price.set) {
    const bool level_page = launcher::parts::HasEffects(*kind);
    const uint8_t saved = level_page ? screen->level : screen->type;
    const uint8_t from = uint8_t(ChoiceOfStock(screen, *kind, part->from));
    (level_page ? screen->level : screen->type) = from;
    const int32_t stock = GetPrice(screen);
    (level_page ? screen->level : screen->type) = saved;
    share = value > 0 ? double(stock) / double(value) : 0.0;
  }
  return part_catalog::PriceOf(*part, value, share);
}

std::optional<int32_t> Owned(const TuningScreen* screen, uint32_t choice) {
  const std::optional<Kind> kind = KindOf(screen);
  const PartDef* part = kind ? PartOfChoice(screen, choice) : nullptr;
  if (!part) {
    return std::nullopt;
  }
  return part_catalog::Owns(Slot(screen), *kind, part->key) ? 1 : 0;
}

std::optional<int32_t> Available(const TuningScreen* screen, uint32_t choice) {
  return PartOfChoice(screen, choice) ? std::optional<int32_t>(1) : std::nullopt;  // unlocked from the start
}

std::optional<int32_t> CurrentChoice(const TuningScreen* screen) {
  const std::optional<Kind> kind = KindOf(screen);
  if (!kind) {
    return std::nullopt;
  }
  const PartDef* fitted = part_catalog::PartAt(CarId(screen), *kind, part_catalog::LevelIn(Setup(screen), *kind));
  if (!fitted) {
    return std::nullopt;
  }
  const std::vector<const PartDef*> parts = Parts(screen, *kind);
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts[i] == fitted) {
      return int32_t(StockCount(screen, *kind) + i);
    }
  }
  return std::nullopt;
}

bool MarkOwned(TuningScreen* screen) {
  const std::optional<Kind> kind = KindOf(screen);
  const PartDef* part = kind ? PartOfChoice(screen, Pick(screen, *kind)) : nullptr;
  if (!part) {
    return false;
  }
  part_catalog::SetOwned(Slot(screen), *kind, part->key, true);
  return true;
}

void AfterEquip(TuningScreen* screen) {
  const std::optional<Kind> kind = KindOf(screen);
  if (!kind) {
    return;
  }
  const bool level_page = launcher::parts::HasEffects(*kind);
  if (int32_t(screen->state) != (level_page ? 5 : 6)) {
    return;
  }
  if (const PartDef* part = PartOfChoice(screen, Pick(screen, *kind))) {
    *LevelWord(screen, *kind) = part->level;
  }
}

void AfterStore(TuningScreen* screen) {
  if (part_catalog::Empty()) {
    return;
  }
  const uint8_t category = uint8_t(int32_t(screen->category));
  const uint8_t item = screen->item;
  for (const ItemKind& i : kItems) {
    // The tables hold choices: an addon choice's level over the number the original wrote.
    screen->category = i.category;
    screen->item = uint8_t(i.item);
    const i32_be* current = CurrentField(screen, i.kind);
    if (current) {
      if (const PartDef* part = PartOfChoice(screen, uint32_t(int32_t(*current)))) {
        *LevelWord(screen, i.kind) = part->level;
      }
    }
  }
  screen->category = category;
  screen->item = item;
}

void AfterLoadCurrent(TuningScreen* screen) {
  if (part_catalog::Empty()) {
    return;
  }
  const uint8_t category = uint8_t(int32_t(screen->category));
  const uint8_t item = screen->item;
  for (const ItemKind& i : kItems) {
    screen->category = i.category;
    screen->item = uint8_t(i.item);
    if (const std::optional<int32_t> choice = CurrentChoice(screen)) {
      if (i32_be* current = CurrentField(screen, i.kind)) {
        *current = *choice;
      }
    }
  }
  screen->category = category;
  screen->item = item;
}

std::optional<uint32_t> NameString(const TuningScreen* screen, uint32_t choice) {
  const PartDef* part = PartOfChoice(screen, choice);
  if (!part) {
    return std::nullopt;
  }
  return new_content::Strings().IdOf("part." + part->car + "." + part->key + ".name");
}

std::optional<std::optional<uint32_t>> HelpString(const TuningScreen* screen, uint32_t choice) {
  const PartDef* part = PartOfChoice(screen, choice);
  if (!part) {
    return std::nullopt;
  }
  return new_content::Strings().IdOf("part." + part->car + "." + part->key + ".help");
}

namespace {

constexpr uint32_t kBrandEntries = 38;  // wheel_prices and wheel_owned per stock brand
constexpr uint32_t kTableBrands = 17;

// The entries past the screen's tables, by brand and model (one tuning screen at a time).
std::map<std::pair<uint32_t, uint32_t>, guest::be<int32_t>> g_prices, g_owned;

bool InTables(uint32_t brand, uint32_t model) { return brand < kTableBrands && model < kBrandEntries; }

const part_catalog::AddonBrand* AddonBrandOf(uint32_t brand) {
  for (const part_catalog::AddonBrand& b : part_catalog::WheelBrands()) {
    if (b.number == brand) {
      return &b;
    }
  }
  return nullptr;
}

}  // namespace

uint32_t BrandCount() { return tuning_data::StockBrandCount() + uint32_t(part_catalog::WheelBrands().size()); }

int32_t StockModels(uint32_t brand) {
  return brand < tuning_data::StockBrandCount() ? int32_t(tuning_data::Brand(brand).count) : 0;
}

std::vector<const PartDef*> WheelsOf(uint32_t brand) {
  std::vector<const PartDef*> out;
  if (part_catalog::Empty() || brand == 0 || brand >= BrandCount()) {
    return out;  // brand 0 is the car's own wheel
  }
  const int32_t room = launcher::parts::kBrandWheels - StockModels(brand);
  for (const PartDef* wheel : part_catalog::PartsOf(-1, Kind::kFrontWheel)) {
    if (wheel->brand != int32_t(brand)) {
      continue;
    }
    if (int32_t(out.size()) >= room) {
      SBX_LOG_WARN("wheels: brand {}'s list is full ({} wheels); wheel {} isn't in the shop", brand,
                   launcher::parts::kBrandWheels, wheel->key);
      continue;
    }
    out.push_back(wheel);
  }
  return out;
}

std::optional<int32_t> WheelNumber(uint32_t brand, int32_t index) {
  const int32_t stock = StockModels(brand);
  if (index < stock || part_catalog::Empty()) {
    return std::nullopt;
  }
  const std::vector<const PartDef*> wheels = WheelsOf(brand);
  const size_t at = size_t(index - stock);
  return at < wheels.size() ? std::optional<int32_t>(wheels[at]->level) : std::nullopt;
}

int32_t AddonWheelCount(uint32_t brand) { return int32_t(WheelsOf(brand).size()); }

uint32_t BrandName(uint32_t brand) {
  if (brand < tuning_data::StockBrandCount()) {
    return uint32_t(int32_t(tuning_data::Brand(brand).name));
  }
  const part_catalog::AddonBrand* addon = AddonBrandOf(brand);
  if (!addon) {
    return uint32_t(int32_t(tuning_data::Brand(0).name));
  }
  if (const std::optional<uint32_t> name = new_content::Strings().IdOf("wheel_brand." + addon->key + ".name")) {
    return *name;
  }
  return BrandName(addon->logo > 0 ? uint32_t(addon->logo) : 0);
}

int32_t BrandLogo(uint32_t brand) {
  if (brand < tuning_data::StockBrandCount()) {
    return tuning_data::Brand(brand).logo;
  }
  const part_catalog::AddonBrand* addon = AddonBrandOf(brand);
  if (!addon) {
    return -1;
  }
  if (const std::optional<int32_t> own = part_catalog::OwnLogoEntry(*addon)) {
    return *own;
  }
  return addon->logo > 0 ? BrandLogo(uint32_t(addon->logo)) : -1;
}

int32_t BrandTabAnimation(uint32_t brand) {
  if (brand < tuning_data::StockBrandCount()) {
    return tuning_data::Brand(brand).tab_animation;
  }
  const part_catalog::AddonBrand* addon = AddonBrandOf(brand);
  return BrandTabAnimation(addon && addon->logo > 0 ? uint32_t(addon->logo) : 1);
}

int32_t PictureNumber(int32_t number) {
  const std::optional<int32_t> from = part_catalog::WheelFrom(number);
  return from ? *from : number;
}

std::optional<uint32_t> WheelName(int32_t number) {
  if (number < launcher::parts::kStockWheels) {
    return std::nullopt;
  }
  const PartDef* wheel = part_catalog::PartAt(-1, Kind::kFrontWheel, number);
  if (!wheel) {
    return std::nullopt;
  }
  if (const std::optional<uint32_t> name = new_content::Strings().IdOf("wheel." + wheel->key + ".name")) {
    return name;
  }
  return uint32_t(1000 + wheel->from);
}

guest::be<int32_t>& PriceEntry(TuningScreen* screen, uint32_t brand, uint32_t model) {
  return InTables(brand, model) ? screen->wheel_prices[brand][model] : g_prices[{brand, model}];
}

guest::be<int32_t>& OwnedEntry(TuningScreen* screen, uint32_t brand, uint32_t model) {
  return InTables(brand, model) ? screen->wheel_owned[brand][model] : g_owned[{brand, model}];
}

int32_t Owned(const TuningScreen* screen, uint32_t brand, uint32_t model) {
  if (InTables(brand, model)) {
    return screen->wheel_owned[brand][model];
  }
  const auto found = g_owned.find({brand, model});
  return found == g_owned.end() ? 0 : int32_t(found->second);
}

void SetWheelPrices(TuningScreen* screen) {
  g_prices.clear();
  const int32_t value = Garage(screen).value;
  for (uint32_t brand = 1; brand < BrandCount(); ++brand) {
    const std::vector<const PartDef*> wheels = WheelsOf(brand);
    // The From wheel's brand's price (50 in the stock rows), unless the wheel gives its own.
    for (size_t i = 0; i < wheels.size(); ++i) {
      const PartDef& wheel = *wheels[i];
      uint32_t from_brand = 1;
      int32_t index = 0;
      tuning_data::BrandOfNumber(wheel.from, from_brand, index);
      const int32_t price = wheel.price.set ? part_catalog::PriceOf(wheel, value, 0.0)
                                            : int32_t(tuning_data::Brand(from_brand).price);
      PriceEntry(screen, brand, uint32_t(StockModels(brand)) + uint32_t(i)) = price;
    }
  }
}

void LoadWheelsOwned(TuningScreen* screen) {
  g_owned.clear();
  for (uint32_t brand = 1; brand < BrandCount(); ++brand) {
    const std::vector<const PartDef*> wheels = WheelsOf(brand);
    for (size_t i = 0; i < wheels.size(); ++i) {
      const bool owned = part_catalog::Owns(launcher::parts::kSaveWideSlot, Kind::kFrontWheel, wheels[i]->key);
      OwnedEntry(screen, brand, uint32_t(StockModels(brand)) + uint32_t(i)) = owned ? 1 : 0;
    }
  }
}

void StoreWheelsOwned(TuningScreen* screen) {
  for (uint32_t brand = 1; brand < BrandCount(); ++brand) {
    const std::vector<const PartDef*> wheels = WheelsOf(brand);
    for (size_t i = 0; i < wheels.size(); ++i) {
      if (Owned(screen, brand, uint32_t(StockModels(brand)) + uint32_t(i)) != 0) {
        part_catalog::SetOwned(launcher::parts::kSaveWideSlot, Kind::kFrontWheel, wheels[i]->key, true);
      }
    }
  }
}

}  // namespace game::tuning_addons
