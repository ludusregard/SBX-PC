// Native garage (--native_career): the garage's list of cars (a car inserted,
// removed, sold).

#include <cstdint>

#include "base/settings.h"
#include "game/car_spec.h"
#include "game/career.h"
#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/save_data.h"

SBX_SETTING_DECLARE(bool, native_career);

namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;

bool On() { return SBX_GET(native_career); }

}  // namespace

namespace game {

namespace {

using Node = SaveListIndex::Node;

Node* NodeAt(SaveListIndex* list, int32_t index) {
  return Element<Node>(AddressOf(list->nodes), uint32_t(index));
}

// The link to the node at `place`: the head, or the node before's next.
guest::i16_be* LinkTo(SaveListIndex* list, uint32_t place) {
  if (place == 0) {
    return &list->head;
  }
  Node* node = NodeAt(list, list->head);
  for (uint32_t n = place - 1; n != 0; n--) {
    node = NodeAt(list, node->next);
  }
  return &node->next;
}

}  // namespace

// GarageList::Remove (sub_82113550): the node at `place` unlinked and put at
// the head of the free nodes.
void GarageListRemove(SaveListIndex* list, uint32_t place) {
  guest::i16_be* link = LinkTo(list, place);
  const int16_t index = *link;
  Node* node = NodeAt(list, index);
  // The game's order of writes (the node first points at itself).
  const int16_t next = node->next;
  node->next = index;
  *link = next;
  const int16_t self = node->next;
  const int16_t free_head = list->free_head;
  list->free_head = self;
  node->next = free_head;
  list->count = int16_t(list->count - 1);
}

// GarageList::Insert (sub_821135B8): the first free node linked in at
// `place` (as FixedList::Link).
void GarageListInsert(SaveListIndex* list, int16_t place) {
  guest::i16_be* after = &list->head;
  if (place != 0) {
    Node* node = NodeAt(list, list->head);
    for (uint32_t n = uint32_t(int32_t(place)); --n != 0;) {
      node = NodeAt(list, node->next);
    }
    after = &node->next;
  }
  const int16_t taken = list->free_head;
  Node* node = NodeAt(list, taken);
  list->free_head = node->next;
  node->next = *after;
  *after = taken;
  list->count = int16_t(list->count + 1);
}

// Garage::InsertCar (sub_82115660): a node linked in at `place` and the car
// copied into its slot.
void GarageInsertCar(Guest& g, SaveGarage* garage, const SavedCar* car, uint32_t place) {
  GarageListInsert(&garage->list, int16_t(place));
  g.Call(sub_8258CB90, &garage->CarAt(place), car, uint32_t(sizeof(SavedCar)));  // memcpy
}

// The car object a garage car's first 1,880 bytes hold.
Car* CarIn(SavedCar* saved) { return At<Car>(AddressOf(saved->car)); }

// Car::SetModelAndClass (sub_82110400): the car set to stock `car_id`; its
// class from the engine type, its +1880 word and its value from the spec.
void CarSetModelAndClass(Guest& g, SavedCar* saved, uint32_t car_id) {
  // The original's frame: an engine type above 7 takes the class from its
  // word at +80, which it never writes.
  guest::StackFrame frame(g.ctx, 128);
  const CarSpec* spec = CarSpecOf(car_id);
  const uint32_t old_1880 = saved->unknown_1880;
  Car* car = CarIn(saved);
  race_setup::SetModel(g, car, car_id);

  const uint8_t engine_type = spec->block2.engine_type;
  uint32_t car_class;
  if (engine_type < 3) {
    car_class = 0;
  } else if (engine_type < 5) {
    car_class = 2;
  } else if (engine_type < 7) {
    car_class = 1;
  } else if (engine_type == 7) {
    car_class = 3;
  } else {
    car_class = *At<u32_be>(frame.Local(80));
  }
  car->setup.unknown_0 = car_class;  // The car's class.

  saved->unknown_1880 = old_1880 == 3 ? 3u : uint32_t(spec->block2.unknown_108);
  saved->value = int32_t(CarSpecValue(car));
}

// Garage::Add (sub_82116E48): a copy of `car` added at the end of the list,
// set to stock as its model; it keeps the source's value when that differs
// from its spec's.
void GarageAdd(Guest& g, SaveData* save, SavedCar* car) {
  // The original's frame, so Car::SetModelAndClass's sits where it did.
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t value = CarSpecValue(CarIn(car));
  SaveGarage* garage = &save->garage;
  GarageInsertCar(g, garage, car, uint32_t(int32_t(garage->list.count)));
  SavedCar* added = &garage->CarAt(uint32_t(int32_t(garage->list.count) - 1));
  CarSetModelAndClass(g, added, CarIn(car)->car_id);
  if (value != 0 && CarSpecValue(CarIn(added)) != value) {
    added->value = int32_t(value);
  }
}

// Garage::Remove (sub_82116D48): the car at `place` taken out; the selection
// moves down when it was after it.
void GarageRemove(SaveData* save, uint32_t place) {
  GarageListRemove(&save->garage.list, place);
  if (int32_t(place) < int32_t(save->garage.selected)) {
    save->garage.selected = save->garage.selected - 1;
  }
}

// Garage::Sell (sub_82116EF0): a car sold counted (at most 9,999), then
// removed.
void GarageSell(SaveData* save, uint32_t place) {
  if (save->stats.unknown_6006 < 9999) {
    save->stats.unknown_6006 = int16_t(save->stats.unknown_6006 + 1);
  }
  GarageRemove(save, place);
}

}  // namespace game

#define SBX_CAREER_FALLBACK(name) \
  REX_FUNC_PROLOGUE();            \
  if (!On()) {                    \
    __imp__##name(ctx, base);     \
    return;                       \
  }                               \
  Guest g(ctx, base);

using namespace game;

// GarageList::Remove and Insert: r3 the garage, r4 the place.
extern "C" REX_FUNC(sub_82113550) {
  SBX_CAREER_FALLBACK(sub_82113550)
  GarageListRemove(&At<SaveGarage>(ctx.r3.u32)->list, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_821135B8) {
  SBX_CAREER_FALLBACK(sub_821135B8)
  GarageListInsert(&At<SaveGarage>(ctx.r3.u32)->list, int16_t(ctx.r4.u32));
}

// Garage::InsertCar: r3 the garage, r4 the car, r5 the place.
extern "C" REX_FUNC(sub_82115660) {
  SBX_CAREER_FALLBACK(sub_82115660)
  GarageInsertCar(g, At<SaveGarage>(ctx.r3.u32), At<SavedCar>(ctx.r4.u32), ctx.r5.u32);
}

// Car::SetModelAndClass: r3 the garage car, r4 the car id.
extern "C" REX_FUNC(sub_82110400) {
  SBX_CAREER_FALLBACK(sub_82110400)
  CarSetModelAndClass(g, At<SavedCar>(ctx.r3.u32), ctx.r4.u32);
}

// Garage::Add: r3 the save, r4 the car.
extern "C" REX_FUNC(sub_82116E48) {
  SBX_CAREER_FALLBACK(sub_82116E48)
  GarageAdd(g, At<SaveData>(ctx.r3.u32), At<SavedCar>(ctx.r4.u32));
}

// Garage::Remove and Sell: r3 the save, r4 the place.
extern "C" REX_FUNC(sub_82116D48) {
  SBX_CAREER_FALLBACK(sub_82116D48)
  GarageRemove(At<SaveData>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82116EF0) {
  SBX_CAREER_FALLBACK(sub_82116EF0)
  GarageSell(At<SaveData>(ctx.r3.u32), ctx.r4.u32);
}
