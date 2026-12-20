// The race event: the opponents a career race offers, in ten location
// groups. Locations 0-3 also get the event's list, read by the race set-up
// and the race world.

#pragma once

#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/save_data.h"
#include "game/track_route.h"

namespace game {

using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

struct EventGroupEntry {
  i16_be item_id;
  i16_be list_index;  // Locations 0-3 only; -1 once promoted past the open ones.
};
GUEST_SIZE(EventGroupEntry, 4);

// Open then locked entries, in one VirtualAlloc block.
struct EventGroup {
  i16_be open;
  i16_be locked;
  ptr<EventGroupEntry> entries;
  ptr<EventGroupEntry> locked_entries;  // entries + open.
};
GUEST_SIZE(EventGroup, 12);

struct RaceEventEntry {
  i32_be item_id;
  track_route::Place start;  // -1, -1 until placed.
  i32_be found;  // 1 open or found among the racers.
};
GUEST_SIZE(RaceEventEntry, 12);

struct RaceEvent {
  static constexpr int kGroups = 10;
  static constexpr int kListedGroups = 4;  // Locations 0 to 3 get the list.

  u32_be section_rival_waiting;  // An unfound list item has a section rival condition.
  // Set by the AI path while the player is on given stretches; both of [0, 1]
  // or [2, 3] let the section rival in.
  u32_be on_stretch[4];
  i16_be count;  // listed_open + listed_locked.
  i16_be listed_open;
  i16_be listed_locked;
  i16_be other_open;  // Groups 4-9.
  i16_be other_locked;
  i16_be mode;
  i16_be mode_streak;
  i16_be location;
  EventGroup groups[kGroups];
  ptr<RaceEventEntry> list;  // VirtualAlloc'ed, `count` entries.
};
GUEST_SIZE(RaceEvent, 160);
GUEST_OFFSET(RaceEvent, count, 20);
GUEST_OFFSET(RaceEvent, mode, 30);
GUEST_OFFSET(RaceEvent, groups, 36);
GUEST_OFFSET(RaceEvent, list, 156);
constexpr uint32_t kRaceEvent = 0x826B5D50;  // Pointer to the event.

struct EventIdList {
  i16_be count;
  i16_be ids[100];
};
GUEST_SIZE(EventIdList, 202);

// A location's pools while RaceEvent::Init builds the event.
struct EventPools {
  EventIdList open;
  EventIdList won;
  EventIdList locked;
  i16_be kept;
};
GUEST_SIZE(EventPools, 608);
GUEST_OFFSET(EventPools, locked, 404);
GUEST_OFFSET(EventPools, kept, 606);

namespace race_event {

// RaceEvent::Current (sub_82141E70)
RaceEvent* Current();
// RaceEvent::Count (sub_82141E80)
uint32_t Count();
// RaceEvent::FirstOwned (sub_82141A28): first found, owned, never-raced item, or -1.
int32_t FirstOwned(guest::Guest& g, const RaceEvent* event);
// RaceEvent::CurrentFirstOwned (sub_82141E50)
int32_t CurrentFirstOwned(guest::Guest& g);
// RaceEvent::UpdateLocation (sub_821430C8)
void UpdateLocation(guest::Guest& g, const guest::i32_be* location);
// Items::Available (sub_82141F50)
int32_t ItemAvailable(guest::Guest& g, uint32_t id);
// RaceEvent::SectionRivalCurrent (sub_82141E28)
int32_t SectionRivalCurrent(guest::Guest& g, const track_route::Place* place);
// RaceEvent::PlaceUnlockedCurrent (sub_82142C60)
int32_t PlaceUnlockedCurrent(guest::Guest& g, const track_route::Place* place,
                             const guest::i32_be* place_them);
// RaceEvent::GroupItem (sub_82141B48): the item at `index` of the location's group.
uint32_t GroupItem(guest::Guest& g, const RaceEvent* event, const guest::i32_be* location,
                   const guest::i32_be* index);
// RaceEvent::RefreshCurrent (sub_821430A8)
int32_t RefreshCurrent(guest::Guest& g);
// RaceEvent::Destroy (sub_82143780)
void Destroy(guest::Guest& g);
// RaceEvent::Make (sub_821437E8): the first owned item out.
bool Make(guest::Guest& g, const guest::i32_be* mode, const guest::i32_be* location,
          guest::i32_be* first_owned);

}  // namespace race_event

}  // namespace game
