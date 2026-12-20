// The tuning screen's part tables: the price, the current
// choice, the owned and unlocked flags of the menu's category and item, and the loaders
// that fill them from the garage car and the save.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_spec.h"
#include "game/race_setup.h"
#include "game/tuning_addons.h"
#include "game/tuning_data.h"
#include "game/tuning_pages.h"
#include "game/tuning_screen.h"

#include <bit>


namespace game {
namespace {

using guest::AddressOf;


// A table's entry; the index isn't checked (the game's addresses wrap in 32 bits).
i32_be& Entry(const i32_be* table, uint32_t index) {
  return *guest::Element<i32_be>(AddressOf(table), index);
}

}  // namespace

// TuningScreen::GetPrice: the menu's choice's price, kept as the last price.
int32_t GetPrice(TuningScreen* screen) {
  // An addon part's row (game/tuning_addons.h).
  if (const std::optional<int32_t> addon = tuning_addons::Price(screen)) {
    screen->price = *addon;
    return screen->price;
  }
  screen->price = 0;
  TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  const uint32_t level = screen->level;
  const uint32_t type = screen->type;
  const uint32_t price_class = uint32_t(int32_t(t.price_class));
  const i32_be* found = nullptr;
  switch (int32_t(screen->category)) {
    case 0:
      if (item == 0) {
        found = &Entry(t.power_prices[0], price_class * 10 + level);
      } else if (item == 1) {
        found = &Entry(t.power_1_prices[0], price_class * 7 + level);
      } else if (item == 2) {
        found = &Entry(t.power_2_prices, level);
      } else if (item == 3) {
        found = &Entry(t.power_3_prices, level);
      }
      break;
    case 1:
      if (item < 3) {
        found = &Entry(t.train[item].prices, level);
      } else if (item == 3) {
        found = &Entry(t.train_3_prices, level);
      } else if (item == 4) {
        found = &Entry(t.train_4.prices, level);
      }
      break;
    case 2:
      found = &Entry(t.body.prices, level);
      break;
    case 3:
      if (item == 0) {
        found = &Entry(t.tire_prices[0], level * 3 + screen->option);
      } else if (item < 3) {
        found = &Entry(t.tires[item - 1].prices[0], level * 3 + screen->option);
      }
      break;
    case 4:
      if (item < 3) {
        found = &Entry(t.aero[item].prices, type);
      } else if (item == 3) {
        found = &Entry(t.aero_3.prices, type);
      } else if (item == 4) {
        found = &Entry(t.aero_4_prices[0], type * 2 + screen->bonnet_choice);
      } else if (item < 9) {
        found = &Entry(t.aero_5_to_8[item - 5].prices, type);
      } else if (item == 9) {
        found = &Entry(t.aero_9_prices, type);
      }
      break;
    case 5:
      if (item == 0) {
        // A stock brand's first 38 models in wheel_prices, else SBX's (game/tuning_addons.h).
        found = &tuning_addons::PriceEntry(screen, uint32_t(int32_t(screen->wheel_brand)),
                                           uint32_t(int32_t(screen->wheel_model)));
      } else if (item == 1) {
        found = &Entry(t.exterior_1.prices, screen->option);
      } else if (item == 2) {
        found = &Entry(t.exterior_2.prices, type);
      } else if (item == 3) {
        found = &Entry(t.exterior_3.prices, type);
      }
      break;
    case 6:
      if (item == 0) {
        found = &Entry(t.interior_0_prices, type);
      } else if (item == 1) {
        found = &Entry(t.interior_1.prices, type);
      } else if (item == 2) {
        found = &Entry(t.interior_2.prices, type);
      } else if (item == 3) {
        if (screen->interior_3_mode == 0) {
          found = &Entry(t.accessory_prices, uint32_t(int32_t(screen->unknown_33548)));
        } else if (screen->interior_3_mode == 1) {
          found = &Entry(t.meter_prices[0], uint32_t(int32_t(screen->unknown_33564)) * 5 +
                                                uint32_t(int32_t(screen->unknown_33572)));
        }
      }
      break;
  }
  if (found != nullptr) {
    screen->price = int32_t(*found);
  }
  return screen->price;
}

// TuningScreen::GetCurrentChoice: the garage car's choice for the menu's item; 0 for none.
int32_t GetCurrentChoice(const TuningScreen* screen) {
  const TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  const uint32_t price_class = uint32_t(int32_t(t.price_class));
  switch (int32_t(screen->category)) {
    case 0:
      if (item == 0) {
        return Entry(t.power_current, price_class);
      } else if (item == 1) {
        return Entry(t.power_1_current, price_class);
      } else if (item == 2) {
        return t.power_2_current;
      } else if (item == 3) {
        return t.power_3_current;
      }
      return 0;
    case 1:
      if (item < 3) {
        return t.train[item].current;
      } else if (item == 3) {
        return t.train_3_current;
      } else if (item == 4) {
        return t.train_4.current;
      }
      return 0;
    case 2:
      return t.body.current;
    case 3:
      if (item == 0) {
        return t.tire_current;
      } else if (item < 3) {
        return t.tires[item - 1].current;
      }
      return 0;
    case 4:
      if (item < 3) {
        return t.aero[item].current;
      } else if (item == 3) {
        return t.aero_3.current;
      } else if (item == 4) {
        return t.aero_4_current;
      } else if (item < 9) {
        return t.aero_5_to_8[item - 5].current;
      } else if (item == 9) {
        return t.aero_9_current;
      }
      return 0;
    case 5:
      if (item == 0) {
        return Entry(screen->wheel_current, uint32_t(int32_t(screen->wheel_part)));
      } else if (item == 1) {
        return t.exterior_1.current;
      } else if (item == 2) {
        return t.exterior_2.current;
      } else if (item == 3) {
        return t.exterior_3.current;
      }
      return 0;
    case 6:
      if (item == 0) {
        return t.interior_0_current;
      } else if (item == 1) {
        return t.interior_1.current;
      } else if (item == 2) {
        return t.interior_2.current;
      } else if (item == 3 && screen->interior_3_mode == 0) {
        return t.accessory_current;
      }
      return 0;
  }
  return 0;
}

// TuningScreen::GetChoiceFlag: whether `choice` of the menu's item is owned (the tires by
// the menu's level; the meters by the row priced).
int32_t GetChoiceFlag(const TuningScreen* screen, uint32_t choice) {
  if (const std::optional<int32_t> addon = tuning_addons::Owned(screen, choice)) {
    return *addon;
  }
  const TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  const uint32_t level = screen->level;
  const uint32_t price_class = uint32_t(int32_t(t.price_class));
  switch (int32_t(screen->category)) {
    case 0:
      if (item == 0) {
        return Entry(t.power_owned[0], price_class * 10 + choice);
      } else if (item == 1) {
        return Entry(t.power_1_owned[0], price_class * 7 + choice);
      } else if (item == 2) {
        return Entry(t.power_2_owned, choice);
      } else if (item == 3) {
        return Entry(t.power_3_owned, choice);
      }
      return 0;
    case 1:
      if (item < 3) {
        return Entry(t.train[item].owned, choice);
      } else if (item == 3) {
        return Entry(t.train_3_owned, choice);
      } else if (item == 4) {
        return Entry(t.train_4.owned, choice);
      }
      return 0;
    case 2:
      return Entry(t.body.owned, choice);
    case 3:
      if (item == 0) {
        return Entry(t.tire_owned[0], level * 3 + choice);
      } else if (item < 3) {
        return Entry(t.tires[item - 1].owned[0], level * 3 + choice);
      }
      return 0;
    case 4:
      if (item < 3) {
        return Entry(t.aero[item].owned, choice);
      } else if (item == 3) {
        return Entry(t.aero_3.owned, choice);
      } else if (item == 4) {
        return Entry(t.aero_4_owned[0], uint32_t(screen->type) * 2 + choice);
      } else if (item < 9) {
        return Entry(t.aero_5_to_8[item - 5].owned, choice);
      } else if (item == 9) {
        return Entry(t.aero_9_owned, choice);
      }
      return 0;
    case 5:
      if (item == 0) {
        return tuning_addons::Owned(screen, uint32_t(int32_t(screen->wheel_brand)), choice);
      } else if (item == 1) {
        return Entry(t.exterior_1.owned, choice);
      } else if (item == 2) {
        return Entry(t.exterior_2.owned, choice);
      } else if (item == 3) {
        return Entry(t.exterior_3.owned, choice);
      }
      return 0;
    case 6:
      if (item == 0) {
        return Entry(t.interior_0_owned, choice);
      } else if (item == 1) {
        return Entry(t.interior_1.owned, choice);
      } else if (item == 2) {
        return Entry(t.interior_2.owned, choice);
      } else if (item == 3) {
        if (screen->interior_3_mode == 0) {
          return Entry(t.accessory_owned, choice);
        } else if (screen->interior_3_mode == 1) {
          return Entry(t.meter_owned[0], uint32_t(int32_t(screen->unknown_33564)) * 5 + choice);
        }
      }
      return 0;
  }
  return 0;
}

// TuningScreen::IsItemAvailable: whether `choice` of the menu's item is unlocked; items
// without unlock flags are always available. The power items only in state 5.
int32_t IsItemAvailable(const TuningScreen* screen, uint32_t choice) {
  if (const std::optional<int32_t> addon = tuning_addons::Available(screen, choice)) {
    return *addon;
  }
  const TuningPartTables& t = screen->parts;
  const uint32_t item = screen->item;
  const uint32_t price_class = uint32_t(int32_t(t.price_class));
  switch (int32_t(screen->category)) {
    case 0:
      if (screen->state != 5) {
        return 1;
      }
      if (item == 0) {
        return Entry(t.power_unlocked[0], price_class * 10 + choice);
      } else if (item == 1) {
        return Entry(t.power_1_unlocked[0], price_class * 7 + choice);
      } else if (item == 2) {
        return Entry(t.power_2_unlocked, choice);
      } else if (item == 3) {
        return Entry(t.power_3_unlocked, choice);
      }
      return 1;
    case 1:
      if (item < 3) {
        return Entry(t.train[item].unlocked, choice);
      } else if (item == 3) {
        return Entry(t.train_3_unlocked, choice);
      } else if (item == 4) {
        return Entry(t.train_4.unlocked, choice);
      }
      return 1;
    case 2:
      return Entry(t.body.unlocked, choice);
    case 3:
      return Entry(t.tire_unlocked, choice);
    case 4:
      if (item == 9) {
        return Entry(t.aero_9_unlocked, choice);
      }
      return 1;
  }
  return 1;
}

namespace {

// The save's part unlock bit `bit` (its words at +104552; a negative bit is never set).
bool PartUnlocked(const TuningScreen* screen, int32_t bit) {
  if (bit < 0) {
    return false;
  }
  const SaveData* save = screen->save;
  const uint32_t word = *guest::Element<u32_be>(AddressOf(save->unknown_104552), uint32_t(bit) >> 5);
  return (word & (1u << (uint32_t(bit) & 31))) != 0;
}

// `count` unlocked flags from consecutive bits.
void LoadUnlockedRow(const TuningScreen* screen, i32_be* flags, int32_t first_bit, int count) {
  for (int i = 0; i < count; i++) {
    flags[i] = PartUnlocked(screen, first_bit + i) ? 1 : 0;
  }
}

}  // namespace

// TuningScreen::LoadUnlockedParts: every part's unlocked flag from the save's unlock bits.
// Power items 0 and 1 use the car's price class's row: classes 0, 2 and 4 are a few bits
// further on than 1 and 3.
void LoadUnlockedParts(TuningScreen* screen) {
  TuningPartTables& t = screen->parts;
  for (int32_t level = 0; level < 10; level++) {
    const int32_t price_class = t.price_class;
    int32_t bit;
    if (price_class == 1 || price_class == 3) {
      bit = level;
    } else if (price_class == 0 || price_class == 2 || price_class == 4) {
      bit = level + 10;
    } else {
      continue;
    }
    Entry(t.power_unlocked[0], uint32_t(price_class * 10 + level)) =
        PartUnlocked(screen, bit) ? 1 : 0;
  }
  for (int32_t level = 0; level < 7; level++) {
    const int32_t price_class = t.price_class;
    int32_t bit;
    if (price_class == 1 || price_class == 3) {
      bit = level + 20;
    } else if (price_class == 0 || price_class == 2 || price_class == 4) {
      bit = level + 27;
    } else {
      continue;
    }
    Entry(t.power_1_unlocked[0], uint32_t(price_class * 7 + level)) =
        PartUnlocked(screen, bit) ? 1 : 0;
  }
  LoadUnlockedRow(screen, t.power_2_unlocked, 34, 7);
  LoadUnlockedRow(screen, t.power_3_unlocked, 41, 7);
  for (int item = 0; item < 3; item++) {
    LoadUnlockedRow(screen, t.train[item].unlocked, 48 + item * 7, 7);
  }
  LoadUnlockedRow(screen, t.train_3_unlocked, 69, 7);
  // Power train item 4: bits 76-79, 81-83 and 85-87.
  for (int32_t level = 0; level < 10; level++) {
    const int32_t bit = level < 4 ? level + 76 : level < 7 ? level + 77 : level + 78;
    t.train_4.unlocked[level] = PartUnlocked(screen, bit) ? 1 : 0;
  }
  LoadUnlockedRow(screen, t.body.unlocked, 88, 7);
  // Tire item 0: level 0 bit 95; the others any of three bits.
  for (int32_t level = 0; level < 5; level++) {
    bool unlocked;
    if (level == 0) {
      unlocked = PartUnlocked(screen, 95);
    } else {
      unlocked = PartUnlocked(screen, level + 95) || PartUnlocked(screen, level + 99) ||
                 PartUnlocked(screen, level + 103);
    }
    t.tire_unlocked[level] = unlocked ? 1 : 0;
  }
  screen->aero_available[9] = PartUnlocked(screen, 187) ? 1 : 0;
  LoadUnlockedRow(screen, t.aero_9_unlocked, 186, 3);
}

namespace {

// A light slot's value as the menu shows it: the car's 0-1 value in degrees.
constexpr float kLightTurn = 360.0f;  // 0x82002204

using base::TruncateToInt32;

// Interior item 0's second choice from the car's two words.
void LoadInterior0Kind(TuningPartTables& t, uint32_t a, uint32_t b) {
  // a 0: 0. a 1 and 2: b 0-3 give 3, 1, 0, 2. a 3: b 0-2 give 2, 0, 1. a 4: b 0-3 give
  // 2, 0, 1, 3. Anything else leaves it.
  static constexpr int32_t kOneTwo[4] = {3, 1, 0, 2};
  static constexpr int32_t kFour[4] = {2, 0, 1, 3};
  if (a == 0) {
    t.unknown_36712 = 0;
  } else if (a < 3) {
    if (b < 4) {
      t.unknown_36712 = kOneTwo[b];
    }
  } else if (a == 3) {
    if (b < 3) {
      t.unknown_36712 = kFour[b];
    }
  } else if (a == 4) {
    if (b < 4) {
      t.unknown_36712 = kFour[b];
    }
  }
}

}  // namespace

// TuningScreen::LoadCurrentChoices: the garage car's current choice of every part, its
// paint and its light slots. Two small tables on the frame are read by the car's words
// unchecked, as the game does.
namespace {

void LoadCurrentChoicesStock(guest::Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t table = frame.Local(80);
  auto stack_word = [&](uint32_t index) { return int32_t(*guest::Element<i32_be>(table, index)); };
  const Car* car = reinterpret_cast<const Car*>(TuningGarageCar(screen).car);
  const CarSetup& s = car->setup;
  TuningPartTables& t = screen->parts;

  Entry(t.power_current, uint32_t(int32_t(t.price_class))) = s.engine_stage;
  Entry(t.power_1_current, uint32_t(int32_t(t.price_class))) = s.intake_level;
  t.power_2_current = s.computer_level;
  t.unknown_35024 = int32_t(uint32_t(s.unknown_20));
  t.power_3_current = s.nitrous_level;
  t.train[0].current = s.transmission_level;
  t.train[1].current = s.drivetrain_level;
  t.train[2].current = s.suspension_level;
  t.train_3_current = s.brake_level;
  switch (int32_t(uint32_t(s.unknown_44))) {
    case 0:
      t.unknown_35496 = 3;
      break;
    case 4:
      t.unknown_35496 = 1;
      break;
    case 5:
      t.unknown_35496 = 4;
      break;
    case 6:
      t.unknown_35496 = 2;
      break;
    default:
      t.unknown_35496 = 0;
      break;
  }
  // Differential: its type's three levels in a row.
  t.train_4.current =
      s.differential_level == 0 ? 0 : s.differential_type * 3 + s.differential_level;
  t.body.current = s.weight_level;
  t.tire_current = 0;
  t.unknown_35824 = 0;
  t.tires[0].current = int32_t(uint32_t(s.front_tire_grade));
  t.tires[0].unknown_64 = s.front_tire_grade == 0 ? 0 : s.front_tire_type - 1;
  t.tires[1].current = int32_t(uint32_t(s.rear_tire_grade));
  t.tires[1].unknown_64 = s.rear_tire_grade == 0 ? 0 : s.rear_tire_type - 1;
  for (int item = 0; item < 3; item++) {
    t.aero[item].current = s.aero_levels[item];
  }
  // Aero item 3 with a sixth type: levels 1 to 10 move up one; anything else is 1.
  const int32_t aero_3 = s.aero_levels[3];
  if (screen->has_sixth_type == 0) {
    t.aero_3.current = aero_3;
  } else if (aero_3 == 0) {
    t.aero_3.current = 0;
  } else if (aero_3 > 0 && aero_3 < 11) {
    t.aero_3.current = aero_3 + 1;
  } else {
    t.aero_3.current = 1;
  }
  t.unknown_36368 = s.aero_levels[4];
  switch (int32_t(s.aero_levels[5])) {
    case 0:
      t.aero_4_current = 0;
      t.unknown_36376 = 0;
      break;
    case 1:
      t.unknown_36376 = 0;
      t.aero_4_current = 1;
      break;
    case 2:
      t.unknown_36376 = 1;
      t.aero_4_current = 1;
      break;
  }
  for (int item = 0; item < 4; item++) {
    t.aero_5_to_8[item].current = s.aero_levels[6 + item];
  }
  t.aero_9_current = s.aero_levels[10];
  screen->wheel_current[1] = s.front_wheel;
  screen->wheel_inch_up[1] = s.front_inch_up;
  screen->wheel_current[2] = s.rear_wheel;
  screen->wheel_inch_up[2] = s.rear_inch_up;
  t.exterior_1.current = int32_t(uint32_t(s.unknown_140[1]));
  t.exterior_2.current = int8_t(car->options.bytes[0]);
  t.exterior_3.current = int32_t(uint32_t(s.unknown_140[2]));

  // The paint: the car's own (-2) or the spec's paint of that number.
  const int32_t paint = int16_t(uint16_t(car->unknown_0));
  if (paint == -2) {
    screen->paint_hue = uint16_t(car->unknown_8);
    screen->paint_saturation = car->unknown_10;
    screen->paint_value = car->unknown_11;
    screen->paint_type = int16_t(uint16_t(car->unknown_6));
  } else {
    const CarSpec* spec = CarSpecOf(car->car_id);
    const Paint* entry =
        guest::Element<Paint>(guest::AddressOf(spec->paints.paints), uint32_t(paint));
    screen->paint_hue = uint16_t(entry->hue);
    screen->paint_saturation = entry->saturation;
    screen->paint_value = entry->unknown_7;
    screen->paint_type = uint16_t(entry->type);
  }

  // The three light slots: kind 0 off, 1 three values, 2 to 11 a pattern (kind - 2) with
  // one value and a word.
  for (int k = 0; k < 3; k++) {
    const CarSlot& slot = car->slots[k];
    const int32_t kind = int32_t(uint32_t(slot.unknown_0));
    i32_be* v = screen->unknown_30628;
    if (kind == 0) {
      screen->unknown_30580[k] = 0;
      v[8 + k] = 0;
      screen->light_kit_colors_a[k] = 180;
      screen->light_kit_colors_b[k] = 180;
      v[k] = 180;
      v[12 + k] = 0;
      v[16 + k] = 180;
    } else if (kind == 1) {
      screen->unknown_30580[k] = 1;
      v[8 + k] = 0;
      screen->light_kit_colors_a[k] = TruncateToInt32(float(slot.values[0]) * kLightTurn);
      screen->light_kit_colors_b[k] = TruncateToInt32(float(slot.values[1]) * kLightTurn);
      v[k] = TruncateToInt32(float(slot.values[2]) * kLightTurn);
      v[12 + k] = 0;
      v[16 + k] = 180;
    } else if (kind >= 2 && kind <= 11) {
      screen->unknown_30580[k] = 0;
      v[8 + k] = 1;
      screen->light_kit_colors_a[k] = 180;
      screen->light_kit_colors_b[k] = 180;
      v[k] = 180;
      v[4 + k] = 0;
      v[12 + k] = kind - 2;
      v[16 + k] = TruncateToInt32(float(slot.values[2]) * kLightTurn);
      v[20 + k] = int32_t(uint32_t(slot.unknown_4));
    }
  }
  // Slot 0's word picks one entry of a table on the frame for eight values.
  static constexpr int32_t kSlotOrder[8] = {0, 6, 4, 2, 1, 3, 7, 5};
  for (uint32_t i = 0; i < 8; i++) {
    *guest::Element<i32_be>(table, i) = kSlotOrder[i];
  }
  const int32_t order = stack_word(uint32_t(car->slots[0].unknown_4));
  for (int i = 0; i < 4; i++) {
    screen->unknown_30628[4 + i] = order;
  }
  for (int i = 0; i < 4; i++) {
    screen->unknown_30628[20 + i] = order;
  }

  t.interior_0_current = int32_t(uint32_t(s.unknown_152));
  LoadInterior0Kind(t, s.unknown_152, s.unknown_156[0]);
  t.interior_1.current = int32_t(uint32_t(s.unknown_156[1]));
  t.interior_2.current = int32_t(uint32_t(s.unknown_156[2]));

  // Interior item 3, the accessory: the car's 0-3 reversed, then its second word (3 and 4
  // swapped for accessory 1).
  const uint32_t accessory = s.unknown_168;
  if (accessory < 4) {
    t.accessory_current = int32_t(3 - accessory);
  }
  if (t.accessory_current == 0) {
    t.unknown_33620 = 0;
  } else {
    const int32_t word = int32_t(uint32_t(s.unknown_172));
    if (t.accessory_current == 1 && word == 3) {
      t.unknown_33620 = 4;
    } else if (t.accessory_current == 1 && word == 4) {
      t.unknown_33620 = 3;
    } else {
      t.unknown_33620 = word;
    }
  }

  // The five meter slots: kind (by a second table on the frame) * 10 + variant.
  static constexpr int32_t kMeterKind[4] = {3, 2, 1, 0};
  for (uint32_t i = 0; i < 4; i++) {
    *guest::Element<i32_be>(table, i) = kMeterKind[i];
  }
  for (int k = 0; k < 5; k++) {
    const TuningSlot& slot = s.slots_176[k];
    const int32_t meter = int32_t(uint32_t(slot.unknown_8));
    if (meter == 0) {
      t.meter_slots[k] = -1;
      continue;
    }
    const int32_t group = int32_t(uint32_t(slot.unknown_0));
    const uint32_t variant = slot.unknown_4;
    int32_t add;
    if (group == 1 && variant < 3) {
      add = variant == 0 ? 1 : variant == 1 ? 0 : 2;
    } else if (group == 2 && variant < 2) {
      add = variant == 0 ? 4 : 3;
    } else {
      continue;
    }
    t.meter_slots[k] = stack_word(uint32_t(meter - 1)) * 10 + add;
  }
}

}  // namespace

void LoadCurrentChoices(guest::Guest& g, TuningScreen* screen) {
  LoadCurrentChoicesStock(g, screen);
  tuning_addons::AfterLoadCurrent(screen);  // addon parts fitted: their choices
}

namespace {

// Price `index` of a row: the car's value times `share`, truncated (as singles).
int32_t Share(int32_t value, float share) { return TruncateToInt32(float(value) * share); }

// A row of prices: the first free, the rest shares of the value.
template <size_t N>
void SetRow(i32_be* row, int32_t value, const float (&shares)[N]) {
  row[0] = 0;
  for (size_t i = 0; i < N; i++) {
    row[i + 1] = Share(value, shares[i]);
  }
}

// The tire grades' prices: level 0 free, then three options a level.
void SetTirePrices(i32_be (&prices)[5][3], int32_t value) {
  static constexpr float kShares[4][3] = {
      {0.12f, 0.1f, 0.08f}, {0.22f, 0.2f, 0.18f}, {0.32f, 0.3f, 0.28f}, {0.42f, 0.4f, 0.38f}};
  for (i32_be& price : prices[0]) {
    price = 0;
  }
  for (int level = 1; level < 5; level++) {
    for (int option = 0; option < 3; option++) {
      prices[level][option] = Share(value, kShares[level - 1][option]);
    }
  }
}

}  // namespace

// TuningScreen::SetPrices: every part's price from the garage car's value. Power item 0's
// level 3 is the value itself; the aero, exterior and interior prices are flat.
void SetPrices(TuningScreen* screen) {
  const int32_t value = TuningGarageCar(screen).value;
  TuningPartTables& t = screen->parts;
  static constexpr float kPower[] = {0.33f, 0.66f, 1.0f, 1.33f, 1.66f, 2.0f, 2.33f, 2.66f, 3.0f};
  i32_be* power = &Entry(t.power_prices[0], uint32_t(int32_t(t.price_class)) * 10);
  SetRow(power, value, kPower);
  power[3] = value;
  static constexpr float kPower1[] = {0.05f, 0.15f, 0.25f, 0.35f, 0.45f, 0.6f};
  SetRow(&Entry(t.power_1_prices[0], uint32_t(int32_t(t.price_class)) * 7), value, kPower1);
  static constexpr float kSevenA[] = {0.07f, 0.2f, 0.33f, 0.47f, 0.6f, 0.75f};
  static constexpr float kSevenB[] = {0.03f, 0.1f, 0.17f, 0.23f, 0.3f, 0.45f};
  SetRow(t.power_2_prices, value, kSevenA);
  SetRow(t.power_3_prices, value, kSevenB);
  SetRow(t.train[0].prices, value, kSevenA);
  SetRow(t.train[1].prices, value, kSevenB);
  static constexpr float kTrain2[] = {0.13f, 0.4f, 0.66f, 0.93f, 1.2f, 1.5f};
  SetRow(t.train[2].prices, value, kTrain2);
  static constexpr float kTrain3[] = {0.1f, 0.3f, 0.5f, 0.7f, 0.9f, 1.2f};
  SetRow(t.train_3_prices, value, kTrain3);
  // The differential: three types of three levels.
  static constexpr float kTrain4[] = {0.07f, 0.33f, 0.6f, 0.08f, 0.42f, 0.75f, 0.1f, 0.5f, 0.9f};
  SetRow(t.train_4.prices, value, kTrain4);
  static constexpr float kBody[] = {0.26f, 0.8f, 1.33f, 1.86f, 2.4f, 3.0f};
  SetRow(t.body.prices, value, kBody);
  SetTirePrices(t.tire_prices, value);
  SetTirePrices(t.tires[0].prices, value);
  SetTirePrices(t.tires[1].prices, value);

  const int32_t aero = Share(value, 0.02f);
  for (TuningPartItem<5>& item : t.aero) {
    item.prices[0] = 0;
    for (int type = 1; type < 5; type++) {
      item.prices[type] = aero;
    }
  }
  // Aero item 3's second type is free while it has a sixth.
  t.aero_3.prices[0] = 0;
  for (int type = 1; type < 6; type++) {
    t.aero_3.prices[type] = screen->has_sixth_type != 0 && type == 1 ? 0 : aero;
  }
  const int32_t bonnet = Share(value, 0.04f);
  t.aero_4_prices[0][0] = 0;
  t.aero_4_prices[0][1] = 0;
  for (int type = 1; type < 5; type++) {
    t.aero_4_prices[type][0] = aero;
    t.aero_4_prices[type][1] = bonnet;
  }
  for (TuningPartItem<4>& item : t.aero_5_to_8) {
    item.prices[0] = 0;
    for (int type = 1; type < 4; type++) {
      item.prices[type] = aero;
    }
  }
  const int32_t half = Share(value, 0.5f);
  t.aero_9_prices[0] = 0;
  t.aero_9_prices[1] = half;
  t.aero_9_prices[2] = half;

  // The wheels: every brand but the first 50 a set (the first's stock wheel
  // free): SBX's WheelBrands table's prices (game/tuning_data.h).
  screen->wheel_prices[0][0] = tuning_data::Brand(0).price;
  for (uint32_t brand = 1; brand < 17; brand++) {
    const int32_t price = tuning_data::Brand(brand).price;
    for (i32_be& entry : screen->wheel_prices[brand]) {
      entry = price;
    }
  }
  tuning_addons::SetWheelPrices(screen);  // addon wheels: their entries after the stock models
  t.exterior_1.prices[0] = 0;
  t.exterior_1.prices[1] = 200;
  for (i32_be& price : t.exterior_2.prices) {
    price = 0;
  }
  t.exterior_3.prices[0] = 0;
  for (int i = 1; i < 4; i++) {
    t.exterior_3.prices[i] = 50;
  }
  t.interior_0_prices[0] = 0;
  for (int i = 1; i < 5; i++) {
    t.interior_0_prices[i] = 100;
  }
  t.interior_1.prices[0] = 0;
  for (int i = 1; i < 4; i++) {
    t.interior_1.prices[i] = 100;
  }
  for (i32_be& price : t.interior_2.prices) {
    price = 0;
  }
  t.accessory_prices[0] = 0;
  for (int i = 1; i < 4; i++) {
    t.accessory_prices[i] = 50;
  }
  for (int row = 0; row < 4; row++) {
    for (i32_be& price : t.meter_prices[row]) {
      price = 50;
    }
  }
}

namespace {

// Bit `bit` of an owned-parts bit array (the garage car's or the save's).
bool PartOwned(const u32_be* bits, uint32_t bit) {
  return (*guest::Element<u32_be>(AddressOf(bits), bit >> 5) & (1u << (bit & 31))) != 0;
}

// `count` owned flags from consecutive bits.
void LoadOwnedRow(const u32_be* bits, i32_be* flags, uint32_t first_bit, int count) {
  for (int i = 0; i < count; i++) {
    flags[i] = PartOwned(bits, first_bit + i) ? 1 : 0;
  }
}

}  // namespace

// TuningScreen::LoadOwnedParts: every part's owned flag, numbered as the unlock bits. Most
// parts are the garage car's; the tires, wheels, interior item 0, accessories and meters
// are the save's (bought once for every car).
void LoadOwnedParts(guest::Guest& g, TuningScreen* screen) {
  TuningPartTables& t = screen->parts;
  const u32_be* car = TuningGarageCar(screen).owned_parts;
  const u32_be* save = screen->save->unknown_104612;
  for (int32_t level = 0; level < 10; level++) {
    const int32_t price_class = t.price_class;
    uint32_t bit;
    if (price_class == 1 || price_class == 3) {
      bit = level;
    } else if (price_class == 0 || price_class == 2 || price_class == 4) {
      bit = level + 10;
    } else {
      continue;
    }
    Entry(t.power_owned[0], uint32_t(price_class * 10 + level)) = PartOwned(car, bit) ? 1 : 0;
  }
  for (int32_t level = 0; level < 7; level++) {
    const int32_t price_class = t.price_class;
    uint32_t bit;
    if (price_class == 1 || price_class == 3) {
      bit = level + 20;
    } else if (price_class == 0 || price_class == 2 || price_class == 4) {
      bit = level + 27;
    } else {
      continue;
    }
    Entry(t.power_1_owned[0], uint32_t(price_class * 7 + level)) = PartOwned(car, bit) ? 1 : 0;
  }
  LoadOwnedRow(car, t.power_2_owned, 34, 7);
  LoadOwnedRow(car, t.power_3_owned, 41, 7);
  for (int item = 0; item < 3; item++) {
    LoadOwnedRow(car, t.train[item].owned, 48 + item * 7, 7);
  }
  LoadOwnedRow(car, t.train_3_owned, 69, 7);
  // Power train item 4: bits 76-79, 81-83 and 85-87.
  for (uint32_t level = 0; level < 10; level++) {
    const uint32_t bit = level < 4 ? level + 76 : level < 7 ? level + 77 : level + 78;
    t.train_4.owned[level] = PartOwned(car, bit) ? 1 : 0;
  }
  LoadOwnedRow(car, t.body.owned, 88, 7);
  // The tires: level 0 always owned, level L's option o from bit 95 + L + 4 * o; the three
  // tire items alike.
  for (uint32_t level = 0; level < 5; level++) {
    for (uint32_t option = 0; option < 3; option++) {
      const int32_t owned = level == 0 || PartOwned(save, 95 + level + 4 * option) ? 1 : 0;
      t.tire_owned[level][option] = owned;
      t.tires[0].owned[level][option] = owned;
      t.tires[1].owned[level][option] = owned;
    }
  }
  for (int item = 0; item < 3; item++) {
    LoadOwnedRow(car, t.aero[item].owned, 108 + item * 11, 5);
  }
  // Aero item 3: with the sixth type, types 0 and 1 are always owned and the rest one bit
  // earlier.
  if (screen->has_sixth_type != 0) {
    t.aero_3.owned[0] = 1;
    t.aero_3.owned[1] = 1;
    for (uint32_t type = 2; type < 6; type++) {
      t.aero_3.owned[type] = PartOwned(car, 140 + type) ? 1 : 0;
    }
  } else {
    LoadOwnedRow(car, t.aero_3.owned, 141, 5);
  }
  // Aero item 4 by type and the bonnet's choice; type 0 always owned.
  for (uint32_t type = 0; type < 5; type++) {
    t.aero_4_owned[type][0] = PartOwned(car, 152 + type) ? 1 : 0;
    t.aero_4_owned[type][1] = PartOwned(car, 158 + type) ? 1 : 0;
  }
  t.aero_4_owned[0][1] = 1;
  t.aero_4_owned[0][0] = 1;
  for (int item = 0; item < 4; item++) {
    LoadOwnedRow(car, t.aero_5_to_8[item].owned, 170 + item * 4, 4);
  }
  LoadOwnedRow(car, t.aero_9_owned, 186, 3);
  // The wheels: wheel number w from bit 189 + w.
  for (auto& brand : screen->wheel_owned) {
    for (i32_be& owned : brand) {
      owned = 0;
    }
  }
  for (uint32_t wheel = 0; wheel < 179; wheel++) {
    if (PartOwned(save, 189 + wheel)) {
      TestAndSetWheelFlag(screen, wheel);  // TuningScreen::TestAndSetWheelFlag
    }
  }
  tuning_addons::LoadWheelsOwned(screen);  // addon wheels: owned in the sidecar save
  LoadOwnedRow(car, t.exterior_1.owned, 389, 2);
  for (i32_be& owned : t.exterior_2.owned) {
    owned = 1;
  }
  LoadOwnedRow(car, t.exterior_3.owned, 391, 4);
  LoadOwnedRow(save, t.interior_0_owned, 395, 5);
  LoadOwnedRow(car, t.interior_1.owned, 400, 4);
  LoadOwnedRow(car, t.interior_2.owned, 404, 6);
  LoadOwnedRow(save, t.accessory_owned, 435, 4);
  // The meters: kind k's row is 3 - k, its five variants from bits 416, 411, 421, 431 and
  // 426 plus k (owned flags only set).
  static constexpr uint32_t kMeterBits[5] = {416, 411, 421, 431, 426};
  for (auto& row : t.meter_owned) {
    for (i32_be& owned : row) {
      owned = 0;
    }
  }
  for (uint32_t kind = 0; kind < 4; kind++) {
    for (uint32_t variant = 0; variant < 5; variant++) {
      if (PartOwned(save, kMeterBits[variant] + kind)) {
        t.meter_owned[3 - kind][variant] = 1;
      }
    }
  }
}

namespace {

// A light slot's value back to the car's 0-1 (1/360; 0x820021BC).
const float kLightStep = std::bit_cast<float>(0x3B360B61u);

// StoreToGarageCar keeps its lookup tables in the 144 bytes below the guest stack pointer
// (without a frame) and reads them by the screen's words unchecked; its int-to-float
// scratch sits there too (the meter table's out-of-range entries read it). Both are kept in
// guest memory as the game does.
class StoreScratch {
 public:
  static constexpr uint32_t kBytes = 144;
  // Offsets in it.
  static constexpr uint32_t kHighVariants = 0;   // Meter variants 3 and 4: 1, 0.
  static constexpr uint32_t kMeterKinds = 16;    // Meter kinds 0-3: 3, 2, 1, 0.
  static constexpr uint32_t kLowVariants = 32;   // Meter variants 0-2: 1, 0, 2.
  static constexpr uint32_t kLightPatterns = 48;  // Light slot orders 0-7.
  // The int-to-float conversions' doublewords.
  static constexpr uint32_t kColorA = 0;
  static constexpr uint32_t kColorB = 8;
  static constexpr uint32_t kValue = 16;
  static constexpr uint32_t kPatternValue = 32;

  explicit StoreScratch(uint32_t base) : base_(base) {}

  template <size_t N>
  void SetTable(uint32_t table, const int32_t (&values)[N]) {
    for (size_t i = 0; i < N; i++) {
      *guest::Element<i32_be>(base_ + table, uint32_t(i)) = values[i];
    }
  }
  int32_t Get(uint32_t table, int32_t index) const {
    return *guest::Element<i32_be>(base_ + table, uint32_t(index));
  }
  // `value` converted to a single as the game does (its doubleword kept).
  float ToSingle(uint32_t at, int32_t value) {
    i32_be* doubleword = guest::At<i32_be>(base_ + at);
    doubleword[0] = value < 0 ? -1 : 0;
    doubleword[1] = value;
    return float(value);
  }

 private:
  uint32_t base_;
};

// The setup's word 44 from TuningPartTables::unknown_35496 (LoadCurrentChoices' inverse); 0
// stands for the car's stock one.
uint32_t StoredUnknown44(const TuningPartTables& t, const Car* car) {
  switch (uint32_t(int32_t(t.unknown_35496))) {
    case 0:
      return car->car_id == 4 ? 6 : (car->car_id == 7 || car->car_id == 12 || car->car_id == 14) ? 5 : 4;
    case 1:
      return 4;
    case 2:
      return 6;
    case 4:
      return 5;
    default:
      return 0;
  }
}

}  // namespace

// TuningScreen::StoreToGarageCar: the screen's choices written back to the garage car (the
// inverse of LoadCurrentChoices). Words the screen holds out of range leave the car's.
namespace {

void StoreToGarageCarStock(guest::Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, StoreScratch::kBytes);
  StoreScratch scratch(frame.Local(0));
  Car* car = reinterpret_cast<Car*>(TuningGarageCar(screen).car);
  CarSetup& s = car->setup;
  const TuningPartTables& t = screen->parts;

  s.engine_stage = Entry(t.power_current, uint32_t(int32_t(t.price_class)));
  s.intake_level = Entry(t.power_1_current, uint32_t(int32_t(t.price_class)));
  s.computer_level = t.power_2_current;
  s.unknown_20 = uint32_t(int32_t(t.unknown_35024));
  s.nitrous_level = t.power_3_current;
  s.transmission_level = t.train[0].current;
  s.drivetrain_level = t.train[1].current;
  s.suspension_level = t.train[2].current;
  s.brake_level = t.train_3_current;
  s.unknown_44 = StoredUnknown44(t, car);
  // Differential: its type's three levels in a row.
  if (t.train_4.current == 0) {
    s.differential_level = 0;
    s.differential_type = 0;
  } else {
    const int32_t choice = int32_t(uint32_t(int32_t(t.train_4.current)) - 1);
    s.differential_level = choice % 3 + 1;
    s.differential_type = choice / 3;
  }
  s.weight_level = t.body.current;
  s.front_tire_grade = uint32_t(int32_t(t.tires[0].current));
  s.front_tire_type = t.tires[0].current == 0 ? 0 : int32_t(uint32_t(int32_t(t.tires[0].unknown_64)) + 1);
  s.rear_tire_grade = uint32_t(int32_t(t.tires[1].current));
  s.rear_tire_type = t.tires[1].current == 0 ? 0 : int32_t(uint32_t(int32_t(t.tires[1].unknown_64)) + 1);
  for (int item = 0; item < 3; item++) {
    s.aero_levels[item] = t.aero[item].current;
  }
  // Aero item 3 with a sixth type: types 2 to 5 move down one, type 1 is -1.
  const int32_t aero_3 = t.aero_3.current;
  if (screen->has_sixth_type == 0) {
    s.aero_levels[3] = aero_3;
  } else if (aero_3 == 0) {
    s.aero_levels[3] = 0;
  } else if (aero_3 >= 2 && aero_3 <= 5) {
    s.aero_levels[3] = aero_3 - 1;
  } else if (aero_3 == 1) {
    s.aero_levels[3] = -1;
  }
  s.aero_levels[4] = t.unknown_36368;
  if (t.aero_4_current == 0) {
    s.aero_levels[5] = 0;
  } else if (t.aero_4_current == 1) {
    if (t.unknown_36376 == 0) {
      s.aero_levels[5] = 1;
    } else if (t.unknown_36376 == 1) {
      s.aero_levels[5] = 2;
    }
  }
  for (int item = 0; item < 4; item++) {
    s.aero_levels[6 + item] = t.aero_5_to_8[item].current;
  }
  s.aero_levels[10] = t.aero_9_current;
  s.front_wheel = screen->wheel_current[1];
  s.front_inch_up = screen->wheel_inch_up[1];
  s.rear_wheel = screen->wheel_current[2];
  s.rear_inch_up = screen->wheel_inch_up[2];
  s.unknown_140[1] = uint32_t(int32_t(t.exterior_1.current));
  car->options.bytes[0] = uint8_t(int32_t(t.exterior_2.current));
  s.unknown_140[2] = uint32_t(int32_t(t.exterior_3.current));

  // The paint; when changed (unknown_36824), the car's own (-2) of that type.
  car->unknown_8 = uint16_t(int32_t(screen->paint_hue));
  car->unknown_10 = uint8_t(int32_t(screen->paint_saturation));
  car->unknown_11 = uint8_t(int32_t(screen->paint_value));
  if (screen->unknown_36824 != 0) {
    const uint16_t word_4 = uint16_t(car->unknown_4);
    car->unknown_0 = 0xFFFE;
    car->unknown_6 = uint16_t(int32_t(screen->paint_type));
    if (word_4 == 0xFFFF) {
      car->unknown_4 = -2;
    }
    car->unknown_2 = 0xFFFE;
  }

  // The three light slots (kind 0 off, 1 three values, 2 to 11 a pattern with one value)
  // and each slot's order from the screen's word.
  static constexpr int32_t kLightPatterns[8] = {0, 4, 3, 5, 2, 7, 1, 6};
  scratch.SetTable(StoreScratch::kLightPatterns, kLightPatterns);
  for (int k = 0; k < 3; k++) {
    CarSlot& slot = car->slots[k];
    const int32_t kind_1 = screen->unknown_30580[k];
    const int32_t pattern = screen->unknown_30628[8 + k];
    if (kind_1 == 0 && pattern == 0) {
      slot.values[0] = 0.0f;
      slot.unknown_0 = 0;
      slot.values[1] = 0.0f;
      slot.values[2] = 0.0f;
    } else if (kind_1 == 1 && pattern == 0) {
      slot.unknown_0 = 1;
      slot.values[0] =
          scratch.ToSingle(StoreScratch::kColorA, screen->light_kit_colors_a[k]) * kLightStep;
      slot.values[1] =
          scratch.ToSingle(StoreScratch::kColorB, screen->light_kit_colors_b[k]) * kLightStep;
      slot.values[2] =
          scratch.ToSingle(StoreScratch::kValue, screen->unknown_30628[k]) * kLightStep;
    } else if (kind_1 == 0 && pattern == 1) {
      slot.values[0] = 0.0f;
      slot.values[1] = 0.0f;
      slot.unknown_0 = uint32_t(int32_t(screen->unknown_30628[12 + k])) + 2;
      slot.values[2] =
          scratch.ToSingle(StoreScratch::kPatternValue, screen->unknown_30628[16 + k]) * kLightStep;
    }
    slot.unknown_4 = uint32_t(scratch.Get(StoreScratch::kLightPatterns, screen->unknown_30628[4 + k]));
  }

  s.unknown_152 = uint32_t(int32_t(t.interior_0_current));
  // Interior item 0's second word (LoadInterior0Kind's inverse).
  const int32_t kind = t.unknown_36712;
  switch (uint32_t(int32_t(t.interior_0_current))) {
    case 0:
      s.unknown_156[0] = 0;
      break;
    case 1:
    case 2: {
      static constexpr uint32_t kOneTwo[4] = {2, 1, 3, 0};
      if (uint32_t(kind) < 4) {
        s.unknown_156[0] = kOneTwo[kind];
      }
      break;
    }
    case 3:
    case 4: {
      // Kind 3 has three.
      static constexpr uint32_t kThreeFour[4] = {1, 2, 0, 3};
      const uint32_t kinds = t.interior_0_current == 3 ? 3 : 4;
      if (uint32_t(kind) < kinds) {
        s.unknown_156[0] = kThreeFour[kind];
      }
      break;
    }
  }
  s.unknown_156[1] = uint32_t(int32_t(t.interior_1.current));
  s.unknown_156[2] = uint32_t(int32_t(t.interior_2.current));

  // The accessory: 0-3 reversed, then its second word (3 and 4 swapped for accessory 1).
  if (uint32_t(int32_t(t.accessory_current)) < 4) {
    s.unknown_168 = 3 - uint32_t(int32_t(t.accessory_current));
  }
  if (s.unknown_168 == 3) {
    s.unknown_172 = 0;
  } else {
    const int32_t word = t.unknown_33620;
    if (s.unknown_168 == 2 && word == 3) {
      s.unknown_172 = 4;
    } else if (s.unknown_168 == 2 && word == 4) {
      s.unknown_172 = 3;
    } else {
      s.unknown_172 = uint32_t(word);
    }
  }

  // The five meter slots from kind * 10 + variant (-1 empty).
  static constexpr int32_t kMeterKinds[4] = {3, 2, 1, 0};
  static constexpr int32_t kLowVariants[3] = {1, 0, 2};
  static constexpr int32_t kHighVariants[2] = {1, 0};
  scratch.SetTable(StoreScratch::kMeterKinds, kMeterKinds);
  scratch.SetTable(StoreScratch::kLowVariants, kLowVariants);
  scratch.SetTable(StoreScratch::kHighVariants, kHighVariants);
  for (int k = 0; k < 5; k++) {
    TuningSlot& slot = s.slots_176[k];
    const int32_t meter = t.meter_slots[k];
    if (meter == -1) {
      slot.unknown_0 = 0;
      slot.unknown_8 = 0;
      continue;
    }
    const int32_t variant = meter % 10;
    if (variant >= 0 && variant <= 2) {
      slot.unknown_0 = 1;
      slot.unknown_4 = uint32_t(scratch.Get(StoreScratch::kLowVariants, variant));
    } else {
      slot.unknown_0 = 2;
      slot.unknown_4 = uint32_t(scratch.Get(StoreScratch::kHighVariants, variant - 3));
    }
    slot.unknown_8 = uint32_t(scratch.Get(StoreScratch::kMeterKinds, meter / 10)) + 1;
  }
}

}  // namespace

void StoreToGarageCar(guest::Guest& g, TuningScreen* screen) {
  StoreToGarageCarStock(g, screen);
  tuning_addons::AfterStore(screen);  // addon choices: their levels
}

// TuningScreen::EquipChoice: the menu's choice written to the garage car's setup (states 5
// to 8: a level, a type, the bonnet's choice, an option). Out-of-range choices leave it.
namespace {

void EquipChoiceStock(TuningScreen* screen) {
  CarSetup& s = reinterpret_cast<Car*>(TuningGarageCar(screen).car)->setup;
  const uint32_t item = screen->item;
  switch (int32_t(screen->state)) {
    case 5: {
      const uint32_t level = screen->level;
      switch (int32_t(screen->category)) {
        case 0: {
          i32_be* const levels[4] = {&s.engine_stage, &s.intake_level, &s.computer_level,
                                     &s.nitrous_level};
          if (item < 4) {
            *levels[item] = int32_t(level);
          }
          break;
        }
        case 1:
          if (item == 0) {
            s.transmission_level = int32_t(level);
          } else if (item == 1) {
            s.drivetrain_level = int32_t(level);
          } else if (item == 2) {
            s.suspension_level = int32_t(level);
          } else if (item == 3) {
            s.brake_level = int32_t(level);
          } else if (item == 4) {
            // Differential: its type's three levels in a row.
            if (level == 0) {
              s.differential_level = 0;
              s.differential_type = 0;
            } else {
              s.differential_level = int32_t(level - 1) % 3 + 1;
              s.differential_type = int32_t(level - 1) / 3;
            }
          }
          break;
        case 2:
          s.weight_level = int32_t(level);
          break;
        case 3:
          // Item 0 both tires, 1 the front, 2 the rear.
          if (item == 0 || item == 1) {
            s.front_tire_grade = level;
          }
          if (item == 0 || item == 2) {
            s.rear_tire_grade = level;
          }
          break;
      }
      break;
    }
    case 6: {
      const uint32_t type = screen->type;
      if (screen->category == 0) {
        if (item == 2) {
          s.unknown_20 = type;
        }
      } else if (screen->category == 4) {
        if (item < 3) {
          s.aero_levels[item] = int32_t(type);
        } else if (item == 3) {
          // With the sixth type: types 2 to 5 move down one, type 1 is -1.
          if (screen->has_sixth_type == 0 || type == 0) {
            s.aero_levels[3] = int32_t(type);
          } else if (type >= 2 && type <= 5) {
            s.aero_levels[3] = int32_t(type) - 1;
          } else if (type == 1) {
            s.aero_levels[3] = -1;
          }
        } else if (item == 4) {
          s.aero_levels[4] = int32_t(type);
          s.aero_levels[5] = 0;
        } else if (item < 10) {
          s.aero_levels[item + 1] = int32_t(type);
        }
      }
      break;
    }
    case 7:
      // Aero item 4's bonnet: 0 none, 1 the first.
      if (screen->category == 4 && item == 4 && screen->bonnet_choice < 2) {
        s.aero_levels[5] = screen->bonnet_choice;
      }
      break;
    case 8:
      // Aero item 4's option: 0 the first bonnet, 1 the second.
      if (screen->category == 4 && item == 4 && screen->option < 2) {
        s.aero_levels[5] = screen->option + 1;
      }
      break;
  }
}

}  // namespace

void EquipChoice(TuningScreen* screen) {
  EquipChoiceStock(screen);
  tuning_addons::AfterEquip(screen);  // an addon choice: its level
}

}  // namespace game

#define SBX_TUNING_TABLES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  guest::Guest g(ctx, base);             \
  (void)g;

// TuningScreen::GetPrice: r3 the screen.
extern "C" GUEST_FUNC(sub_821CB698) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CB698)
  ctx.r3.u64 = uint32_t(game::GetPrice(guest::At<game::TuningScreen>(ctx.r3.u32)));
}

// GetPrice's aero item 0 (a table target only): r3 the screen.
extern "C" GUEST_FUNC(sub_821CB840) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CB840)
  game::TuningScreen* screen = guest::At<game::TuningScreen>(ctx.r3.u32);
  screen->price = int32_t(game::Entry(screen->parts.aero[0].prices, screen->type));
  ctx.r3.u64 = uint32_t(int32_t(screen->price));
}

// TuningScreen::GetCurrentChoice: r3 the screen.
extern "C" GUEST_FUNC(sub_821CBDA0) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CBDA0)
  ctx.r3.u64 = uint32_t(game::GetCurrentChoice(guest::At<game::TuningScreen>(ctx.r3.u32)));
}

// TuningScreen::GetChoiceFlag: r3 the screen, r4 the choice.
extern "C" GUEST_FUNC(sub_821CC170) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CC170)
  ctx.r3.u64 = uint32_t(game::GetChoiceFlag(guest::At<game::TuningScreen>(ctx.r3.u32), ctx.r4.u32));
}

// TuningScreen::IsItemAvailable: r3 the screen, r4 the choice.
extern "C" GUEST_FUNC(sub_821CC050) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CC050)
  ctx.r3.u64 = uint32_t(game::IsItemAvailable(guest::At<game::TuningScreen>(ctx.r3.u32), ctx.r4.u32));
}

// TuningScreen::LoadUnlockedParts: r3 the screen.
extern "C" GUEST_FUNC(sub_821CE500) {
  SBX_TUNING_TABLES_FALLBACK(sub_821CE500)
  game::LoadUnlockedParts(guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::LoadCurrentChoices: r3 the screen.
extern "C" GUEST_FUNC(sub_821D88F0) {
  SBX_TUNING_TABLES_FALLBACK(sub_821D88F0)
  game::LoadCurrentChoices(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::SetPrices: r3 the screen (left in r3).
extern "C" GUEST_FUNC(sub_821D9198) {
  SBX_TUNING_TABLES_FALLBACK(sub_821D9198)
  game::SetPrices(guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::LoadOwnedParts: r3 the screen.
extern "C" GUEST_FUNC(sub_821D9EF0) {
  SBX_TUNING_TABLES_FALLBACK(sub_821D9EF0)
  game::LoadOwnedParts(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::StoreToGarageCar: r3 the screen.
extern "C" GUEST_FUNC(sub_821DB068) {
  SBX_TUNING_TABLES_FALLBACK(sub_821DB068)
  game::StoreToGarageCar(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::EquipChoice: r3 the screen (left in r3; Refresh passes it on).
extern "C" GUEST_FUNC(sub_821DD888) {
  SBX_TUNING_TABLES_FALLBACK(sub_821DD888)
  game::EquipChoice(guest::At<game::TuningScreen>(ctx.r3.u32));
}
