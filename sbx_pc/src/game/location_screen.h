// The location screen (the parking area, [0x8280DE60]): the type 5 mode's
// screen that shows a location's opponents' cars in its scenery and its two
// UI movies (21 the menus, 30 an opponent's card).

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::u32_be;

// A picture loaded from the archive for the card or a list entry.
// 16 bytes of their own pages (VirtualAlloc).
struct LocationPicture {
  u32_be loaded;
  u32_be id;       // What the screen asks for it by.
  u32_be texture;  // Its MovieTexture record (operator new).
  u32_be xpr;      // The XPR made from the file (operator new).
};
GUEST_OFFSET(LocationPicture, xpr, 12);
GUEST_SIZE(LocationPicture, 16);

// The ids waiting for a load, a ring of 32 from `start`.
struct LocationPictureQueue {
  u32_be ids[32];
  u32_be count;
  u32_be start;
};
GUEST_SIZE(LocationPictureQueue, 136);

// The parking area's camera (240 bytes; LocationScreen::ResetView and
// UpdateView, CourseView::Draw).
struct LocationView {
  u32_be unknown_0[5];  // Reset to 0, 0, 1, 0, 1.
  uint8_t unknown_20[12];
  Vector eye;
  Vector target;
  Vector unknown_64;  // Reset to (0, 0, 0, 1).
  Vector unknown_80;  // Reset to (0, 0, 0, 1).
  f32_be unknown_96[2];
  f32_be roll;
  f32_be zoom;
  Matrix unknown_112;  // Reset to identity.
  Matrix unknown_176;  // Reset to identity.
};
GUEST_OFFSET(LocationView, unknown_20, 20);
GUEST_OFFSET(LocationView, eye, 32);
GUEST_OFFSET(LocationView, target, 48);
GUEST_OFFSET(LocationView, roll, 104);
GUEST_OFFSET(LocationView, zoom, 108);
GUEST_SIZE(LocationView, 240);

// The opponent card's animation by location and offset (24-byte entries at
// [0x826264D8]: location x 2 + the item's location offset).
struct LocationCardAnimation {
  // ShowCard: the card's named animation; its row is node + 1 in scene 2 and
  // node + 6 in scene 3. The second is shown too when the opponent has a card.
  i32_be first_named;
  i32_be second_named;
  u32_be mark_child;  // The child of the first row shown as its mark.
  u32_be unknown_12;
  u32_be card_text;   // The text (scene -1, child 12) when the opponent has a card.
  i32_be named;  // Movie 30's named animation (Transition17).
};
GUEST_OFFSET(LocationCardAnimation, mark_child, 8);
GUEST_OFFSET(LocationCardAnimation, card_text, 16);
GUEST_OFFSET(LocationCardAnimation, named, 20);
GUEST_SIZE(LocationCardAnimation, 24);

struct LocationScreen {
  // Pictures by address, in two sets.
  struct Pictures {
    u32_be pictures[32];
    u32_be count;
  };

  u32_be unknown_0;
  u32_be state;  // 2 once page 7 has asked to leave.
  Pictures pictures_a;
  LocationPictureQueue queue_a;  // Set a's loads.
  Pictures pictures_b;
  LocationPictureQueue queue_b;  // Set b's loads.
  u32_be unknown_544[2];  // The pictures shown when a set has no match.
  // CourseView::Draw (camera_modes.cpp) draws the scenery from the view.
  u32_be scenery;
  uint8_t unknown_556[4];
  LocationView view;  // Reset by sub_82225310.
  u32_be opponent;        // The opponent shown: its index in the group.
  u32_be group;           // The location's opponent group (RaceEvent::GroupItem).
  u32_be opponent_count;  // The group's opponents (cars parked).
  u32_be list_count;      // The location list's rows.
  u32_be leaving;         // The location menu's leave picked.
  u32_be unknown_820;     // Set for a won item of race kinds 3 to 5.
  u32_be models[7];  // Each opponent's car model: its index in the car scene's pool 7.
  u32_be location;  // The location shown: its camera animation (UpdateView), page 8's save halfword.
  u32_be teardown_started;  // PollSceneTeardown has started the scene's teardown.
  i32_be teardown_polls;    // Its polls left.
  u32_be unknown_864;
  u32_be unknown_868;   // The unlock shown (HasMoreUnlocks).
  i32_be unlock_entry;  // +872, in the unlock table +876.
  u32_be unlock_table;
  i32_be next_page;        // Set by messages 14, 15 and 20; -1 none.
  i32_be next_transition;  // The transition to it, -1 none.
  u32_be unknown_888;
  u32_be light_card;  // +892: 1 the card's color 2.
  u32_be fade_started;  // PollLoad has started the screen's fade (ScreenFades::FadeOut).
  u32_be resumed;  // ModeType5::Resume sets it.
  uint8_t unknown_904[8];
};
GUEST_OFFSET(LocationScreen, pictures_a, 8);
GUEST_OFFSET(LocationScreen, queue_a, 140);
GUEST_OFFSET(LocationScreen, pictures_b, 276);
GUEST_OFFSET(LocationScreen, queue_b, 408);
GUEST_OFFSET(LocationScreen, unknown_544, 544);
GUEST_OFFSET(LocationScreen, scenery, 552);
GUEST_OFFSET(LocationScreen, view, 560);
GUEST_OFFSET(LocationScreen, opponent, 800);
GUEST_OFFSET(LocationScreen, opponent_count, 808);
GUEST_OFFSET(LocationScreen, leaving, 816);
GUEST_OFFSET(LocationScreen, models, 824);
GUEST_OFFSET(LocationScreen, location, 852);
GUEST_OFFSET(LocationScreen, teardown_started, 856);
GUEST_OFFSET(LocationScreen, unlock_entry, 872);
GUEST_OFFSET(LocationScreen, next_page, 880);
GUEST_OFFSET(LocationScreen, light_card, 892);
GUEST_OFFSET(LocationScreen, fade_started, 896);
GUEST_OFFSET(LocationScreen, resumed, 900);
GUEST_SIZE(LocationScreen, 912);

// [each] the object (VirtualAlloc'd): the pages, the screen and four menus.
constexpr uint32_t kLocationPages = 0x8280DE58;
constexpr uint32_t kLocationMenu = 0x8280DE5C;
constexpr uint32_t kLocationScreen = 0x8280DE60;
constexpr uint32_t kLocationMenu2 = 0x8280DE64;
constexpr uint32_t kLocationMenu3 = 0x8280DE68;
constexpr uint32_t kLocationMenu4 = 0x8280DE6C;

inline LocationScreen* TheLocationScreen() {
  return guest::At<LocationScreen>(*guest::At<u32_be>(kLocationScreen));
}

struct FrontEndScreen;
// LocationScreen::InitStates (sub_8222CD00): the machine's transitions.
void LocationScreenInitStates(guest::Guest& g, FrontEndScreen* machine);
// ParkingArea::SetUpScene (sub_82225548), from hooks/parking_area_wheels.cpp's
// wrapper: `machine` the screen's machine.
void ParkingAreaSetUpScene(guest::Guest& g, FrontEndScreen* machine);
// LocationScreen::UpdateView (sub_82225918): the location's camera and the course view's lights.
void LocationScreenUpdateView(guest::Guest& g);

}  // namespace game
