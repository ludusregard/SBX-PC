// Front-end car license plates.

#include "game/front_end_car_draw.h"

#include "base/settings.h"
#include "game/guest_types.h"


namespace {

struct FrontEndCar {
  uint8_t unknown_0[2640];
  guest::u32_be front_plate_shown;
  uint8_t unknown_2644[1932];
  guest::u32_be rear_plate_shown;
};
GUEST_OFFSET(FrontEndCar, rear_plate_shown, 4576);

void SetPlates(uint32_t address, bool shown) {
  FrontEndCar* car = guest::At<FrontEndCar>(address);
  car->front_plate_shown = shown;
  car->rear_plate_shown = shown;
}


}  // namespace

void game::PlatesShow(uint32_t car) { SetPlates(car, true); }
void game::PlatesHide(uint32_t car) { SetPlates(car, false); }

// Plates::Show and Plates::Hide: r3 the car. Return r3.
extern "C" GUEST_FUNC(sub_820DEF48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::PlatesShow(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820DEF58) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::PlatesHide(ctx.r3.u32);
}
