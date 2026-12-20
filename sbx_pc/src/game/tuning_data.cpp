// The tuning's designer numbers as data (see tuning_data.h).

#include "game/tuning_data.h"

#include "game/table_refs.h"
#include "launcher/car_addons.h"

namespace game::tuning_data {

namespace {

// SBX's own (Source="engine"): no image rows, so no stock address.
const TableRef<TuningConstantsRow> kTuningConstants{"TuningConstants", 0, 1};
const TableRef<i32_be> kCarInchUps{"CarInchUps", 0, 23};
const TableRef<WheelBrandRow> kWheelBrands{"WheelBrands", 0, 17};

}  // namespace

const TuningConstantsRow& Constants() { return kTuningConstants[0]; }

int32_t MaxInchUp(int32_t car_id) {
  if (car_id < 0) {
    return 0;
  }
  // An addon car's row is the registry's (its base car's, or its own).
  if (uint32_t(car_id) < kCarInchUps.Count() || car_id >= launcher::cars::kFirstAddonId) {
    return kCarInchUps[uint32_t(car_id)];
  }
  return 0;
}

uint32_t StockBrandCount() { return kWheelBrands.Count(); }

const WheelBrandRow& Brand(uint32_t brand) { return kWheelBrands[brand]; }

bool BrandOfNumber(int32_t number, uint32_t& brand, int32_t& index) {
  for (uint32_t b = 0; b < StockBrandCount(); ++b) {
    const WheelBrandRow& row = Brand(b);
    if (number >= row.first && number < row.first + row.count) {
      brand = b;
      index = number - row.first;
      return true;
    }
  }
  return false;
}

}  // namespace game::tuning_data
