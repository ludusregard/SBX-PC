// The front end's garage stage that shows a car, and the records it's built from.

#pragma once

#include "game/fixed_list.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/menu.h"
#include "game/physics.h"
#include "game/race_screens.h"
#include "game/screen_constructors.h"
#include "game/save_data.h"
#include "game/stand_models.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// One of the tuning screen's decal images (the vinyl and sticker editors'
// pictures): a TGA loaded through the archive and made a texture.
struct DecalImage {
  static constexpr uint32_t kNone = 0;
  static constexpr uint32_t kLoading = 1;
  static constexpr uint32_t kLoaded = 2;

  u32_be asset;   // -1 none.
  u32_be handle;  // The archive's load.
  u32_be state;   // kNone, kLoading or kLoaded.
  u32_be buffer;  // The TGA file (VirtualAlloc).
  u32_be size;
  u32_be loaded;  // Loaded, not yet made a texture.
  u32_be requested;
  u32_be texture_header;
  u32_be texture_data;
};
GUEST_SIZE(DecalImage, 36);

// A texture kept aside while its entry shows another (DecalImages::SwapKept).
struct KeptTexture {
  u32_be header;
  u32_be data;
};
GUEST_SIZE(KeptTexture, 8);

// The tuning screen's decal images (the screen's +10048).
struct DecalImages {
  static constexpr int kImages = 200;

  DecalImage images[kImages];
  DecalImage spare;  // Used for swaps.
  KeptTexture kept[kImages];
  u32_be vinyl_placeholders[2];    // Movie 13's textures to restore (pages 0 and 1).
  u32_be sticker_placeholders[2];  // Movie 14's (kinds 2 and 3).
  u32_be unknown_8852;
};
GUEST_SIZE(DecalImages, 8856);
GUEST_OFFSET(DecalImages, spare, 7200);
GUEST_OFFSET(DecalImages, kept, 7236);
GUEST_OFFSET(DecalImages, vinyl_placeholders, 8836);
GUEST_OFFSET(DecalImages, sticker_placeholders, 8844);

// A decal as the vinyl and sticker editors edit it.
struct TuningDecal {
  i32_be x;
  i32_be y;
  f32_be angle;  // Degrees.
  f32_be scale;
  u32_be flip;
  u32_be unknown_20;
};
GUEST_SIZE(TuningDecal, 24);

// The positions an editor page keeps its decal within (tables in the image, by page).
struct TuningDecalBounds {
  i32_be x_min;
  i32_be x_max;
  i32_be y_min;
  i32_be y_max;
};
GUEST_SIZE(TuningDecalBounds, 16);

// Where an editor page shows its decals: an offset and two scales.
struct TuningLayout {
  i32_be x;
  i32_be y;
  f32_be size_scale;
  f32_be position_scale;
};
GUEST_SIZE(TuningLayout, 16);

// A part item's tables in the tuning screen: each choice's (level's or type's) price,
// whether it's unlocked and owned, and the garage car's current choice.
template <int N>
struct TuningPartItem {
  i32_be prices[N];
  i32_be current;
  i32_be owned[N];
};

template <int N>
struct TuningUnlockablePartItem {
  i32_be prices[N];
  i32_be unlocked[N];
  i32_be current;
  i32_be owned[N];
};

// A tire item's tables: by level and option.
struct TuningTireItem {
  i32_be prices[5][3];
  i32_be current;
  i32_be unknown_64;
  i32_be owned[5][3];
};
GUEST_SIZE(TuningTireItem, 128);

// The part tables (TuningScreen::GetPrice, GetCurrentChoice, GetChoiceFlag and
// IsItemAvailable read them). Power items 0 and 1 have a row per price class.
struct TuningPartTables {
  // Interior item 3 (an accessory or a meter): mode 0's and mode 1's tables.
  i32_be accessory_prices[8];
  i32_be accessory_current;
  i32_be unknown_33620;
  i32_be accessory_owned[4];
  i32_be meter_prices[8][5];
  i32_be meter_slots[5];  // The five meter slots' choices (kind * 10 + variant), -1 empty.
  i32_be meter_owned[4][5];
  i32_be price_class;  // 0 to 4, from the car.
  // Power.
  i32_be power_prices[5][10];
  i32_be power_unlocked[5][10];
  i32_be power_current[5];
  i32_be power_owned[5][10];
  i32_be power_1_prices[5][7];
  i32_be power_1_unlocked[5][7];
  i32_be power_1_current[5];
  i32_be power_1_owned[5][7];
  i32_be power_2_prices[7];
  i32_be power_2_unlocked[7];
  i32_be power_2_current;
  i32_be unknown_35024;
  i32_be power_2_owned[7];
  i32_be power_3_prices[7];
  i32_be power_3_unlocked[7];
  i32_be unknown_35112[7];
  i32_be power_3_current;
  i32_be power_3_owned[7];
  // Power train.
  TuningUnlockablePartItem<7> train[3];
  i32_be train_3_prices[7];
  i32_be train_3_unlocked[7];
  i32_be train_3_current;
  i32_be unknown_35496;
  i32_be train_3_owned[7];
  TuningUnlockablePartItem<10> train_4;
  // Body.
  TuningUnlockablePartItem<7> body;
  // Tires: item 0's unlocked flags sit between its prices and its current choice.
  i32_be tire_prices[5][3];
  i32_be tire_unlocked[5];
  i32_be tire_current;
  i32_be unknown_35824;
  i32_be tire_owned[5][3];
  TuningTireItem tires[2];
  // Aero.
  TuningPartItem<5> aero[3];
  TuningPartItem<6> aero_3;
  i32_be aero_4_prices[5][2];  // By type and the bonnet's choice.
  i32_be unknown_36368;
  i32_be aero_4_current;
  i32_be unknown_36376;
  i32_be aero_4_owned[5][2];
  TuningPartItem<4> aero_5_to_8[4];
  i32_be aero_9_prices[3];
  i32_be aero_9_unlocked[3];
  i32_be aero_9_current;
  i32_be aero_9_owned[3];
  // Exterior items 1 to 3 (item 0, the wheels, has its own tables).
  TuningPartItem<2> exterior_1;
  TuningPartItem<3> exterior_2;
  TuningPartItem<4> exterior_3;
  // Interior items 0 to 2.
  i32_be interior_0_prices[5];
  i32_be interior_0_current;
  i32_be unknown_36712;
  i32_be interior_0_owned[5];
  TuningPartItem<4> interior_1;
  TuningPartItem<6> interior_2;
};
GUEST_OFFSET(TuningPartTables, meter_prices, 33640 - 33584);
GUEST_OFFSET(TuningPartTables, meter_slots, 33800 - 33584);
GUEST_OFFSET(TuningPartTables, meter_owned, 33820 - 33584);
GUEST_OFFSET(TuningPartTables, price_class, 33900 - 33584);
GUEST_OFFSET(TuningPartTables, power_unlocked, 34104 - 33584);
GUEST_OFFSET(TuningPartTables, power_current, 34304 - 33584);
GUEST_OFFSET(TuningPartTables, power_owned, 34324 - 33584);
GUEST_OFFSET(TuningPartTables, power_1_prices, 34524 - 33584);
GUEST_OFFSET(TuningPartTables, power_1_current, 34804 - 33584);
GUEST_OFFSET(TuningPartTables, power_1_owned, 34824 - 33584);
GUEST_OFFSET(TuningPartTables, power_2_prices, 34964 - 33584);
GUEST_OFFSET(TuningPartTables, power_2_current, 35020 - 33584);
GUEST_OFFSET(TuningPartTables, power_2_owned, 35028 - 33584);
GUEST_OFFSET(TuningPartTables, power_3_prices, 35056 - 33584);
GUEST_OFFSET(TuningPartTables, power_3_current, 35140 - 33584);
GUEST_OFFSET(TuningPartTables, power_3_owned, 35144 - 33584);
GUEST_OFFSET(TuningPartTables, train, 35172 - 33584);
GUEST_OFFSET(TuningPartTables, train_3_prices, 35436 - 33584);
GUEST_OFFSET(TuningPartTables, train_3_current, 35492 - 33584);
GUEST_OFFSET(TuningPartTables, train_3_owned, 35500 - 33584);
GUEST_OFFSET(TuningPartTables, train_4, 35528 - 33584);
GUEST_OFFSET(TuningPartTables, body, 35652 - 33584);
GUEST_OFFSET(TuningPartTables, tire_prices, 35740 - 33584);
GUEST_OFFSET(TuningPartTables, tire_unlocked, 35800 - 33584);
GUEST_OFFSET(TuningPartTables, tire_current, 35820 - 33584);
GUEST_OFFSET(TuningPartTables, tire_owned, 35828 - 33584);
GUEST_OFFSET(TuningPartTables, tires, 35888 - 33584);
GUEST_OFFSET(TuningPartTables, aero, 36144 - 33584);
GUEST_OFFSET(TuningPartTables, aero_3, 36276 - 33584);
GUEST_OFFSET(TuningPartTables, aero_4_prices, 36328 - 33584);
GUEST_OFFSET(TuningPartTables, aero_4_current, 36372 - 33584);
GUEST_OFFSET(TuningPartTables, aero_4_owned, 36380 - 33584);
GUEST_OFFSET(TuningPartTables, aero_5_to_8, 36420 - 33584);
GUEST_OFFSET(TuningPartTables, aero_9_prices, 36564 - 33584);
GUEST_OFFSET(TuningPartTables, aero_9_unlocked, 36576 - 33584);
GUEST_OFFSET(TuningPartTables, aero_9_current, 36588 - 33584);
GUEST_OFFSET(TuningPartTables, exterior_1, 36604 - 33584);
GUEST_OFFSET(TuningPartTables, exterior_2, 36624 - 33584);
GUEST_OFFSET(TuningPartTables, exterior_3, 36652 - 33584);
GUEST_OFFSET(TuningPartTables, interior_0_prices, 36688 - 33584);
GUEST_OFFSET(TuningPartTables, interior_0_current, 36708 - 33584);
GUEST_OFFSET(TuningPartTables, interior_0_owned, 36716 - 33584);
GUEST_OFFSET(TuningPartTables, interior_1, 36736 - 33584);
GUEST_OFFSET(TuningPartTables, interior_2, 36772 - 33584);
GUEST_SIZE(TuningPartTables, 36824 - 33584);

// The tuning shop screen: its state machine, the menus' state, the selected garage car's
// part tables and the editors' decals.
struct TuningScreen {
  static constexpr int kHistory = 63;
  static constexpr int kVinyls = 6;     // Two pages of three layers.
  static constexpr int kStickers = 40;  // Eight areas of five slots.
  static constexpr int kAreaSlots = 5;

  StateTable machine;
  u32_be movies_loaded;   // Movies 2, 13 and 14.
  u32_be waits_for_open;  // After loading, wait for message 12.
  u32_be deletes_movies;  // On unload.
  uint8_t unknown_9620[20];
  i32_be unknown_9640;  // 1 or 2: Command23 replays the vinyl page's animation by it, then clears it.
  u32_be unknown_9644;
  u32_be unknown_9648;
  i32_be state;     // The menu's state (3 the shop's main menu); 5 and 6 show the power graph.
  i32_be category;  // 0 power, 1 power train, 2 body, 3 tires, 4 aero, 5 exterior, 6 interior.
  uint8_t item;     // In the category.
  uint8_t level;  // The page cursors (TuningScreen::PageCursor).
  uint8_t type;
  uint8_t bonnet_choice;
  uint8_t option;  // A color, hardness or door type.
  uint8_t dialog_cursor;
  uint8_t unknown_9666[3];
  uint8_t unknown_9669[3];
  u32_be unknown_9672;
  uint8_t item_count;  // The pages' counts (TuningScreen::PageItemCount).
  uint8_t level_count;
  uint8_t type_count;
  uint8_t row_count;
  uint8_t option_count;
  uint8_t unknown_9681[3];
  i32_be unknown_9684;     // 17 at creation.
  i32_be unknown_9688[5];  // -1 at creation.
  u32_be refresh;          // The menu is redrawn while set.
  u32_be unknown_9712;
  u32_be unknown_9716;  // Set on the first run.
  u32_be unknown_9720;  // Set when a page's command is to end it.
  u32_be unknown_9724;  // The command ends now.
  u32_be pages_enabled;  // The input pages run only while set.
  u32_be unknown_9732;
  u32_be unknown_9736;
  u32_be unknown_9740[4];
  i32_be history[kHistory];  // States to go back to.
  uint8_t history_depth;
  uint8_t unknown_10009[3];
  i32_be stand_action;  // A decal update for the stand, -1 none.
  u32_be busy_icon[5];  // Shown, the movie, three named animations.
  ptr<ScreenPages> pages;  // The command queue.
  ptr<MenuCursor> category_menu;
  ptr<MenuCursor> editor_menu;
  DecalImages decal_images;
  ptr<SaveData> save;
  uint8_t unknown_18908[4];
  CarData car_data;
  // The car's numbers as shown (TuningScreen::SetCarStats).
  i32_be shown_displacement;  // The engine's +20, probably its displacement.
  i32_be shown_weight;        // The mass and both axles' wheel masses, twice.
  i32_be shown_power;         // The power curve's most power.
  f32_be shown_torque;        // Its peak torque in kgf m.
  u32_be turbo;               // The car spec's.
  u32_be unknown_20788;       // The car spec's byte +130 (0 to 4).
  u32_be save_copy[5];        // The save's +8 to +27 (at set-up and after the stickers are saved).
  uint8_t unknown_20812[4];
  // A SceneModelRecord: the stand model's record, kept when an item is accepted
  // (TuningScreen::InputItems).
  uint8_t stand_record[4244];
  uint8_t unknown_25060[12];
  u32_be unknown_25072;
  u32_be unknown_25076;
  u32_be unknown_25080;
  uint8_t unknown_25084[8];
  i32_be day;      // The career day, at most 999.
  i32_be weekday;
  u32_be unknown_25100;
  u32_be unknown_25104;
  u32_be type_list_row;  // The type list's cursor row (the type less its first shown), probably.
  u32_be previous_type_list_row;  // type_list_row before the last step.
  i32_be money;  // The save's, read by TuningScreen::SetUp.
  i32_be price;  // The last price looked up.
  uint8_t unknown_25124;
  uint8_t unknown_25125[3];
  u32_be aero_available[10];
  u32_be has_third_type;     // Aero item 9's third type (0 for a car with one body kit).
  u32_be has_sixth_type;     // Aero item 3's sixth type (its types are remapped while set).
  u32_be slot_available[5];  // The interior's five slots.
  i32_be wheel_part;  // 0 both, 1 the front, 2 the rear.
  u32_be unknown_25200;
  i32_be wheel_brand;  // The wheels' part group or brand (0 to 16).
  u32_be unknown_25208;
  i32_be brand_list_offset;  // The brand page's list: its names are read at the brand less this.
  u32_be unknown_25216;
  i32_be wheel_model;
  i32_be wheel_last_model;  // The brand's list's last index.
  i32_be picked_inch_up;  // The inch page's (state 17) inch-up.
  u32_be unknown_25232[3];
  i32_be second_wheels_step;  // The stand: 1 add the second wheels, 2 paint them.
  i32_be wheel_prices[17][38];  // By group (brand) and model.
  i32_be wheel_current[3];      // Both, the front, the rear.
  i32_be wheel_inch_up[3];     // Both (unused), the front, the rear.
  i32_be wheel_owned[17][38];
  i32_be paint_row;  // The paint page's (state 18) row: 0 to 4 (4 the paint type).
  // The paint page's (state 18) color: its hue, saturation, value and type.
  i32_be picked_hue;
  i32_be picked_saturation;
  i32_be picked_value;
  i32_be picked_paint_type;
  u32_be unknown_30460[4];
  // The garage car's body paint: its hue, saturation, value and type (Paint's).
  i32_be paint_hue;
  i32_be paint_saturation;
  i32_be paint_value;
  i32_be paint_type;
  i32_be light_kit_group;
  u32_be unknown_30496;
  i32_be light_kit_kind;  // The light kit page's row: 0, 1 or 2 (remove).
  u32_be unknown_30504;
  i32_be light_kit_a_row;  // Kind 0's page row: 0 to 4.
  i32_be light_kit_a[4];  // Kind 0's: the group's choice and its color.
  u32_be unknown_30528[4];
  i32_be light_kit_b_row;  // Kind 1's page row: 0 to 3.
  i32_be light_kit_b[3];  // Kind 1's: the choice and its color.
  u32_be unknown_30560[5];
  i32_be unknown_30580[4];  // Light slot k: set for its kind 1.
  i32_be light_kit_colors_a[4];  // Each group's.
  i32_be light_kit_colors_b[4];
  i32_be unknown_30628[24];  // Light slots' values (TuningScreen::LoadCurrentChoices).
  i32_be editor_page;  // The vinyl editor's page, or the sticker editor's area.
  u32_be unknown_30728;
  i32_be editor_slot;  // The vinyl layer or sticker slot (5 and 6 the buttons).
  u32_be unknown_30736;
  i32_be editor_operation;  // A placed sticker's: 0 edit, 1 order, 2 image, 3 remove.
  u32_be unknown_30744;
  i32_be edit_row;  // The sticker edit page's: 0 move, 1 rotate, 2 scale, 3 flip, 4 look.
  u32_be unknown_30752;
  i32_be order_slot;  // The slot the order page moves.
  i32_be order_move;  // Its last move, 1 or 2 (which pair of slots swapped; 0 none).
  u32_be picked_image;
  u32_be image_group;  // The picked image's group (0 to 11).
  u32_be unknown_30772[2];
  u32_be sticker_dialog_row;
  u32_be editor_last_page;
  u32_be editor_last_layer;
  u32_be unknown_30792;
  u32_be last_image;  // The image list's last index.
  TuningLayout layouts[2];  // The vinyl and sticker editors'.
  TuningDecal decal;        // The one being edited.
  TuningDecal vinyl_backup;  // Put back by the vinyl position, angle and scale pages' B.
  TuningDecal vinyls[kVinyls];
  TuningDecal saved_vinyls[kVinyls];
  i32_be vinyl_ids[kVinyls];
  i32_be saved_vinyl_ids[kVinyls];  // -1 empty.
  i32_be layer_order[3];  // The layer order page's work list.
  u32_be layer_order_indices[3];
  TuningDecal saved_stickers[kStickers];
  i32_be saved_sticker_ids[kStickers];
  TuningDecal stickers[kStickers];  // By area and slot.
  i32_be sticker_ids[kStickers];    // -1 an empty slot.
  i32_be sticker_order[kAreaSlots];  // The order page's work list.
  u32_be solo_hold;     // The slot shown alone while held.
  u32_be preview_hold;  // The picker shows the placed sticker while held.
  u32_be unknown_33508;  // Set when the garage car's id is 0.
  TuningDecal decal_backup;  // Put back by the move, rotate and scale pages' B.
  i32_be picker_wait;  // Ticks the sticker picker waits.
  i32_be interior_3_mode;  // Interior item 3's tables: 0 the accessory's, 1 the meter's.
  u32_be unknown_33544;
  i32_be unknown_33548;  // The accessory row priced.
  u32_be unknown_33552;
  i32_be unknown_33556;  // A cockpit page's row.
  u32_be unknown_33560;
  i32_be unknown_33564;  // The meter row priced.
  u32_be unknown_33568;
  i32_be unknown_33572;  // The meter column priced.
  u32_be unknown_33576[2];
  TuningPartTables parts;
  u32_be unknown_36824;
};
GUEST_OFFSET(TuningScreen, movies_loaded, 9608);
GUEST_OFFSET(TuningScreen, unknown_9644, 9644);
GUEST_OFFSET(TuningScreen, state, 9652);
GUEST_OFFSET(TuningScreen, item, 9660);
GUEST_OFFSET(TuningScreen, option, 9664);
GUEST_OFFSET(TuningScreen, unknown_9672, 9672);
GUEST_OFFSET(TuningScreen, dialog_cursor, 9665);
GUEST_OFFSET(TuningScreen, item_count, 9676);
GUEST_OFFSET(TuningScreen, option_count, 9680);
GUEST_OFFSET(TuningScreen, unknown_9684, 9684);
GUEST_OFFSET(TuningScreen, refresh, 9708);
GUEST_OFFSET(TuningScreen, unknown_9720, 9720);
GUEST_OFFSET(TuningScreen, pages_enabled, 9728);
GUEST_OFFSET(TuningScreen, history, 9756);
GUEST_OFFSET(TuningScreen, history_depth, 10008);
GUEST_OFFSET(TuningScreen, unknown_9640, 9640);
GUEST_OFFSET(TuningScreen, stand_action, 10012);
GUEST_OFFSET(TuningScreen, busy_icon, 10016);
GUEST_OFFSET(TuningScreen, pages, 10036);
GUEST_OFFSET(TuningScreen, editor_menu, 10044);
GUEST_OFFSET(TuningScreen, decal_images, 10048);
GUEST_OFFSET(TuningScreen, save, 18904);
GUEST_OFFSET(TuningScreen, car_data, 18912);
GUEST_OFFSET(TuningScreen, shown_displacement, 20768);
GUEST_OFFSET(TuningScreen, turbo, 20784);
GUEST_OFFSET(TuningScreen, save_copy, 20792);
GUEST_OFFSET(TuningScreen, aero_available, 25128);
GUEST_OFFSET(TuningScreen, unknown_25072, 25072);
GUEST_OFFSET(TuningScreen, unknown_25100, 25100);
GUEST_OFFSET(TuningScreen, type_list_row, 25108);
GUEST_OFFSET(TuningScreen, money, 25116);
GUEST_OFFSET(TuningScreen, unknown_25124, 25124);
GUEST_OFFSET(TuningScreen, has_third_type, 25168);
GUEST_OFFSET(TuningScreen, stand_record, 20816);
GUEST_OFFSET(TuningScreen, previous_type_list_row, 25112);
GUEST_OFFSET(TuningScreen, has_sixth_type, 25172);
GUEST_OFFSET(TuningScreen, slot_available, 25176);
GUEST_OFFSET(TuningScreen, price, 25120);
GUEST_OFFSET(TuningScreen, wheel_part, 25196);
GUEST_OFFSET(TuningScreen, wheel_brand, 25204);
GUEST_OFFSET(TuningScreen, brand_list_offset, 25212);
GUEST_OFFSET(TuningScreen, wheel_model, 25220);
GUEST_OFFSET(TuningScreen, picked_inch_up, 25228);
GUEST_OFFSET(TuningScreen, second_wheels_step, 25244);
GUEST_OFFSET(TuningScreen, paint_row, 30440);
GUEST_OFFSET(TuningScreen, picked_hue, 30444);
GUEST_OFFSET(TuningScreen, picked_paint_type, 30456);
GUEST_OFFSET(TuningScreen, light_kit_a_row, 30508);
GUEST_OFFSET(TuningScreen, light_kit_group, 30492);
GUEST_OFFSET(TuningScreen, light_kit_a, 30512);
GUEST_OFFSET(TuningScreen, light_kit_b_row, 30544);
GUEST_OFFSET(TuningScreen, light_kit_b, 30548);
GUEST_OFFSET(TuningScreen, light_kit_colors_a, 30596);
GUEST_OFFSET(TuningScreen, unknown_33508, 33508);
GUEST_OFFSET(TuningScreen, day, 25092);
GUEST_OFFSET(TuningScreen, wheel_last_model, 25224);
GUEST_OFFSET(TuningScreen, editor_page, 30724);
GUEST_OFFSET(TuningScreen, editor_operation, 30740);
GUEST_OFFSET(TuningScreen, edit_row, 30748);
GUEST_OFFSET(TuningScreen, order_slot, 30756);
GUEST_OFFSET(TuningScreen, order_move, 30760);
GUEST_OFFSET(TuningScreen, unknown_33556, 33556);
GUEST_OFFSET(TuningScreen, light_kit_kind, 30500);
GUEST_OFFSET(TuningScreen, picked_image, 30764);
GUEST_OFFSET(TuningScreen, sticker_dialog_row, 30780);
GUEST_OFFSET(TuningScreen, editor_last_page, 30784);
GUEST_OFFSET(TuningScreen, last_image, 30796);
GUEST_OFFSET(TuningScreen, vinyl_backup, 30856);
GUEST_OFFSET(TuningScreen, layouts, 30800);
GUEST_OFFSET(TuningScreen, decal, 30832);
GUEST_OFFSET(TuningScreen, vinyls, 30880);
GUEST_OFFSET(TuningScreen, saved_vinyls, 31024);
GUEST_OFFSET(TuningScreen, vinyl_ids, 31168);
GUEST_OFFSET(TuningScreen, saved_vinyl_ids, 31192);
GUEST_OFFSET(TuningScreen, layer_order, 31216);
GUEST_OFFSET(TuningScreen, layer_order_indices, 31228);
GUEST_OFFSET(TuningScreen, saved_stickers, 31240);
GUEST_OFFSET(TuningScreen, saved_sticker_ids, 32200);
GUEST_OFFSET(TuningScreen, stickers, 32360);
GUEST_OFFSET(TuningScreen, sticker_ids, 33320);
GUEST_OFFSET(TuningScreen, sticker_order, 33480);
GUEST_OFFSET(TuningScreen, solo_hold, 33500);
GUEST_OFFSET(TuningScreen, decal_backup, 33512);
GUEST_OFFSET(TuningScreen, picker_wait, 33536);
GUEST_OFFSET(TuningScreen, interior_3_mode, 33540);
GUEST_OFFSET(TuningScreen, unknown_33564, 33564);
GUEST_OFFSET(TuningScreen, wheel_prices, 25248);
GUEST_OFFSET(TuningScreen, wheel_current, 27832);
GUEST_OFFSET(TuningScreen, wheel_owned, 27856);
GUEST_OFFSET(TuningScreen, parts, 33584);
GUEST_OFFSET(TuningScreen, wheel_inch_up, 27844);
GUEST_OFFSET(TuningScreen, paint_hue, 30476);
GUEST_OFFSET(TuningScreen, paint_type, 30488);
GUEST_OFFSET(TuningScreen, unknown_30580, 30580);
GUEST_OFFSET(TuningScreen, unknown_30628, 30628);
GUEST_OFFSET(TuningScreen, unknown_36824, 36824);
GUEST_SIZE(TuningScreen, 36828);

// The car dealer's list: the shown car is the entry at first + offset.
struct CarDealerEntry {
  uint8_t unknown_0[8432];
  u32_be car_id;
};
GUEST_OFFSET(CarDealerEntry, car_id, 8432);

// The car dealer's data (VirtualAlloc'd by CarDealer::Create, [0x826C7E9C]).
struct CarDealerList {
  u32_be unknown_0;
  u32_be garage_empty;  // BuildLists: the save's garage has no car (leaving starts the first race).
  u32_be unknown_8;     // Set when the first car is declined (Destroy: state 14).
  u32_be detail_open;  // The spec sheet's open (CarDealer::CloseDetail clears it).
  u32_be answered_yes;  // The dialog's answer (OnYes sets it, OnNo clears it).
  u32_be busy_shown;  // CarDealer::Update: the busy sign is up while the stand loads.
  u32_be unknown_24;  // Buy: set, the player's name is taken (dialog 3's answer).
  u32_be stand_shown;  // The stand shows the list's car (Update keeps its model loaded).
  u32_be stand_loaded;  // GarageStage::ReloadModel's answer for the shown car.
  u32_be dialog;  // The dialog asked: 1 message 40's, 2 the purchase (OnYes pays).
  u32_be unknown_40;  // The kind menu's row to open on.
  u32_be unknown_44;  // The kind picked. AfterDetail: nonzero back to the car's page, else leaves.
  i32_be first;
  i32_be offset;
  u32_be color_row;        // The color picked: its row and the first row shown
  u32_be color_first_row;  // (ReloadStandModel clears both).
  u32_be player_name[5];  // The save's +8 to +27 (a name record).
  i32_be money;          // The save's money word (+6116).
  i32_be weekday;        // The save's day, mod 7.
  i32_be day;            // The save's day, 999 at most.
  i32_be garage_count;   // The save's garage cars.
  u32_be garage_slots;   // The save's garage size (SaveGarage::unknown_98412).
  CarEntryList lists[2];  // The cars for sale, by the spec's list byte.
  u32_be entries;  // A table of CarDealerEntry pointers (one of the lists).
  SwatchList swatches;  // The car's colors (hooks/paint_swatches.cpp reads them).
};
GUEST_OFFSET(CarDealerList, detail_open, 12);
GUEST_OFFSET(CarDealerList, unknown_44, 44);
GUEST_OFFSET(CarDealerList, stand_loaded, 32);
GUEST_OFFSET(CarDealerList, first, 48);
GUEST_OFFSET(CarDealerList, color_first_row, 60);
GUEST_OFFSET(CarDealerList, player_name, 64);
GUEST_OFFSET(CarDealerList, money, 84);
GUEST_OFFSET(CarDealerList, garage_slots, 100);
GUEST_OFFSET(CarDealerList, lists, 104);
GUEST_OFFSET(CarDealerList, entries, 1136);
GUEST_OFFSET(CarDealerList, swatches, 1140);
GUEST_SIZE(CarDealerList, 1196);

// An interior choice as the car keeps it.
struct CarInteriorChoice {
  i32_be a;
  u32_be b;
  u32_be c;  // 0: none.
};
GUEST_SIZE(CarInteriorChoice, 12);

// Car + 1644: CarSetup's first 244 bytes, the settings the scene model's record is
// made from. A view until CarSetup names them.
struct CarSetupWords {
  uint8_t unknown_0[16];
  u32_be unknown_16;
  u32_be unknown_20;
  uint8_t unknown_24[20];
  u32_be caliper;  // The brake calipers' choice (the record's +4124).
  u32_be unknown_48;
  uint8_t unknown_52[8];
  i32_be light_kit;  // 1-2: one kit, 3-5: two, 6: the third (the record's +3876, +3880).
  uint8_t unknown_64[80];
  u32_be unknown_144;
  uint8_t unknown_148[4];
  u32_be unknown_152[4];
  i32_be accessory;  // 3: none (then the record keeps its own).
  u32_be unknown_172;
  CarInteriorChoice choices[5];
  uint8_t unknown_236[8];
};
GUEST_SIZE(CarSetupWords, 244);
GUEST_OFFSET(CarSetupWords, caliper, 44);
GUEST_OFFSET(CarSetupWords, unknown_48, 48);
GUEST_OFFSET(CarSetupWords, light_kit, 60);
GUEST_OFFSET(CarSetupWords, unknown_144, 144);
GUEST_OFFSET(CarSetupWords, accessory, 168);
GUEST_OFFSET(CarSetupWords, choices, 176);

// A body kit's entry (BodyKits, two per model block, the kit's; blocks 0-17;
// game/table_refs.h): the aero part levels it sets, -1 keeps the car's own.
struct BodyKitEntry {
  i32_be part_0;
  i32_be part_2;
  i32_be part_3;
  i32_be part_10;
  i32_be part_5;  // Unless the kit's flag 0x1 keeps the car's.
  i32_be part_4;  // Unless the kit's flag 0x2 keeps the car's.
};
GUEST_SIZE(BodyKitEntry, 24);

// A garage car ([0x8280DEC8]: the two players', back to back): a car
// record's first 1,880 bytes (a Car's, race_setup.h; Car::Reset clears them),
// then the stand's settings.
struct GarageCar {
  static constexpr uint32_t kCarBytes = 1880;

  uint8_t car[kCarBytes];
  u32_be unknown_1880;
  f32_be unknown_1884[2];
  u32_be unknown_1892[2];
  struct Settings {
    u32_be words[15];
  } settings;  // Copied from the defaults at 0x826B2D24.
  u32_be unknown_1960;
  u32_be from_garage;  // Copied from the player's garage (the type 8 pick).
};
GUEST_SIZE(GarageCar, 1968);
GUEST_OFFSET(GarageCar, settings, 1900);
GUEST_OFFSET(GarageCar, from_garage, 1964);
constexpr uint32_t kGarageCars = 0x8280DEC8;

// A rival list entry (the build screen's item): one rival's car build.
struct RivalListEntry {
  i32_be id;      // Its index in the screen's entries.
  i32_be group;   // Its category; categories 48 and 49 split by mode (48 to 55).
  i32_be result;  // 0 not raced, 1 raced, 2 won.
  u32_be unknown_12;
  i32_be special;  // 2 category 48, 1 category 49, else 0.
  i32_be location;
  i32_be mode;   // The unlock's mode mask 1, 2, 4 or 7 as 0 to 3.
  i32_be level;  // The unlock's level.
  u32_be flags;  // 1, 3 or 7 by the result; 8 once the save's bit is set.
  u32_be seen_flags;  // The flags when last seen (the save's build state).
  u32_be bit_set;     // The save's bit for it.
  u32_be unknown_44;
  u32_be build;  // For Car::FromBuild.
};
GUEST_SIZE(RivalListEntry, 52);
GUEST_OFFSET(RivalListEntry, flags, 32);
GUEST_OFFSET(RivalListEntry, build, 48);

// The rival list's entries by address, linked by index.
using RivalEntryList = FixedList<400, u32_be>;
GUEST_SIZE(RivalEntryList, 3212);

// A group of rival entries (3,252 bytes).
struct RivalListGroup {
  i32_be index;
  i32_be mode;      // Its last entry's; the category the list filters by (0 to 4).
  i32_be level;     // Its last entry's.
  i32_be location;  // Its entries' common one: -1 none, -2 mixed.
  i32_be won_percent;
  i32_be count;
  i32_be won;
  u32_be all_won;
  u32_be has_new;  // An entry's flags changed since it was seen.
  i32_be special;  // 2 groups 48 to 51, 1 groups 52 to 55.
  RivalEntryList entries;
};
GUEST_SIZE(RivalListGroup, 3252);
GUEST_OFFSET(RivalListGroup, entries, 40);

// TXR_MenuRivalList's data ([0x826C7EF0]): the build screen's. The first menu
// list ([0x826C7EE8]) steps through the shown groups, a group's entries, one
// entry on the stand or its details; the second ([0x826C7EEC]) the groups.
struct RivalListScreen {
  static constexpr int kEntries = 400;
  static constexpr int kGroups = 56;

  // A menu list's selection and scroll, kept while another level shows.
  struct Kept {
    u32_be selection;
    u32_be scroll;
  };

  u32_be status_set;  // SetUpStatus has run.
  u32_be name[5];     // The save's +8 to +27 (SetChildNameText).
  u32_be money;
  i32_be weekday;
  i32_be day;  // At most 999.
  RivalListGroup groups[kGroups];
  RivalListEntry entries[kEntries];
  u32_be shown_groups[kGroups];  // The groups of the category, by address.
  u32_be shown_group_count;
  RivalEntryList shown_entries;  // The chosen group's.
  i32_be category;               // The groups' mode shown, 0 to 4.
  Kept kept_groups;
  Kept kept_entries;
  Kept kept_stand;
  uint8_t unknown_206416[4];
  i32_be won_score;  // The entries won x 0.25.
  u32_be has_mode3_group;
  u32_be shows_car;    // Set: the stand shows the selected entry's car.
  u32_be car_shown;    // The stand's model was reloaded and the car set on it.
  u32_be selected;     // The entry shown.
  u32_be busy_shown;   // The stand's busy marker is shown.
};
GUEST_OFFSET(RivalListScreen, groups, 36);
GUEST_OFFSET(RivalListScreen, entries, 0x2C784);
GUEST_OFFSET(RivalListScreen, shown_groups, 202948);
GUEST_OFFSET(RivalListScreen, shown_group_count, 203172);
GUEST_OFFSET(RivalListScreen, shown_entries, 203176);
GUEST_OFFSET(RivalListScreen, category, 206388);
GUEST_OFFSET(RivalListScreen, kept_groups, 206392);
GUEST_OFFSET(RivalListScreen, kept_stand, 206408);
GUEST_OFFSET(RivalListScreen, won_score, 206420);
GUEST_OFFSET(RivalListScreen, shows_car, 0x3265C);
GUEST_OFFSET(RivalListScreen, busy_shown, 0x32668);
GUEST_SIZE(RivalListScreen, 206444);

// GarageCar::Reset (sub_82110370) and GarageCars::StaticInit (sub_825BF2C8)
// (car_makers.cpp; the stage's other calls are in garage_stage.h).
void GarageCarReset(guest::Guest& g, GarageCar* car);
void InitGarageCars(guest::Guest& g);

}  // namespace game
