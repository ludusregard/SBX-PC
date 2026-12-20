// Race screen pages, menu lists, menus and dialog.

#pragma once

#include "game/guest_types.h"
#include "game/menu.h"
#include "game/save_data.h"

namespace game {

using guest::i16_be;
using guest::i32_be;
using guest::f32_be;
using guest::u32_be;

// A screen's page and step: the draw runs `page` (-1 while a step runs), the
// update runs the step `pending` (-1 none), then shows `next`, or runs
// `pending_after` when one is queued (-1 none).
struct ScreenPages {
  i32_be page;
  i32_be next;
  i32_be unknown_8;  // The page before the step.
  i32_be pending;
  i32_be pending_after;
  i32_be unknown_20;
  u32_be unknown_24;  // The step has started (the steps' started word).
};
GUEST_SIZE(ScreenPages, 28);

// A menu's rows (menu_list.cpp). Signed words kept as the files using them read them.
struct MenuList {
  u32_be count;
  u32_be unknown_4[2];  // The first row shown, and where it was before this tick.
  u32_be shown;  // Most entries shown at once.
  u32_be selection;  // The row picked, from the first row shown.
  u32_be previous_selection;
  u32_be unknown_24[2];  // The move this tick (1 down, -1 up), and left or right (-1, 1).
  u32_be unknown_32;     // The move wrapped past an end.
  u32_be unknown_36[6];  // MenuList::Init's r7 to r10 and two stack words: the
                         // down, up, left, right, accept and cancel actions.
  u32_be unknown_60;  // The player whose buttons it reads.
  u32_be unknown_64;  // MenuList::Init's r6: moves wrap past the ends.
  u32_be enabled;     // Address of the entries' flag words.
};
GUEST_OFFSET(MenuList, shown, 12);
GUEST_OFFSET(MenuList, unknown_36, 36);
GUEST_OFFSET(MenuList, selection, 16);
GUEST_OFFSET(MenuList, enabled, 68);

// MenuList (menu_list.cpp): Fit (sub_822099D8; `reset` keeps no move),
// Accepted, Cancelled, StartPressed and Pressed166 (pressed this tick while the
// list didn't move: sub_82209AE8, sub_82209B78, sub_82209C08, sub_82209D28),
// Fired (sub_82209DB8) and Update (sub_82209F78).
void MenuListFit(MenuList* list, bool reset);
// The list moved this tick: it's stepping or scrolled.
inline bool MenuListMoved(const MenuList* list) {
  return list->unknown_24[0] != 0 || list->unknown_4[0] != list->unknown_4[1];
}
bool MenuListAccepted(guest::Guest& g, const MenuList* list);
bool MenuListCancelled(guest::Guest& g, const MenuList* list);
bool MenuListStartPressed(guest::Guest& g, const MenuList* list);
bool MenuListPressed166(guest::Guest& g, const MenuList* list);
bool MenuListFired(guest::Guest& g, const MenuList* list, uint32_t action);
void MenuListUpdate(guest::Guest& g, MenuList* list);
// Selection, SetSelection (the old one kept as the previous), SetEnabled and
// IsEnabled (race_screens.cpp: sub_8242B828, sub_822099C8, sub_822099A8,
// sub_822099B8).
uint32_t MenuListSelection(const MenuList* list);
void MenuListSetSelection(MenuList* list, uint32_t row);
void MenuListSetEnabled(MenuList* list, uint32_t row, uint32_t enabled);
uint32_t MenuListIsEnabled(const MenuList* list, uint32_t row);

// MenuList::Release (sub_82209958, race_hud_object.cpp): its enabled flags freed.
void ReleaseMenuList(guest::Guest& g, MenuList* list);

// The race dialog and system link flags (race_hud_object.cpp): the dialog's
// confirmed flag set (sub_8220FA68), the online match freed (sub_8220FA80),
// whether the system link's results are ready (sub_8220FC18, 1 or 0; the
// flags of what isn't set) and the results done (sub_8220FCA0).
void RaceDialogSetConfirmed();
void RaceFreeOnlineMatch(guest::Guest& g);
uint32_t SystemLinkResultsReady(guest::Guest& g);
void SystemLinkResultsDone();

// ScreenPages::Init, Go and Finish (sub_82209840, sub_82209810, sub_822097D0):
// Init shows `page`; Go shows `page` now when `step` is -1, else runs `step`
// (then `after`, -1 none) and shows `page` once they end; Finish ends the
// running step when `done`.
void ScreenPagesInit(ScreenPages* pages, int32_t page);
void ScreenPagesGo(ScreenPages* pages, int32_t page, int32_t step, int32_t after);
void ScreenPagesFinish(ScreenPages* pages, bool done);
// Runs the step of the pages at [pages_global] (`run_step` takes its number
// and started word, true when done), then ScreenPages::Finish. Returns false
// when no step was running. The pages are read again after the step.
template <typename RunStep>
bool StepPages(uint32_t pages_global, RunStep run_step) {
  ScreenPages* pages = guest::At<ScreenPages>(*guest::At<u32_be>(pages_global));
  const int32_t step = pages->pending;
  if (step == -1) {
    return false;
  }
  const bool done = step < 0 || run_step(step, &pages->unknown_24);
  ScreenPagesFinish(guest::At<ScreenPages>(*guest::At<u32_be>(pages_global)), done);
  return true;
}

struct MovieNode;

// The race screens' UI movie calls, the movie by its address (race_screens.cpp):
// UiMovie::Play, Loop, Finish, LoopLast and Run (0 once the animation
// playing has ended), and SetNodeText with a string's one argument (0 for none).
void PlayAnimation(guest::Guest& g, uint32_t movie, int32_t scene, int32_t animation,
                   uint32_t with_next = 0);
void LoopAnimation(guest::Guest& g, uint32_t movie, int32_t scene, int32_t animation);
void FinishAnimation(guest::Guest& g, uint32_t movie, int32_t scene, int32_t animation);
void LoopLastAnimation(guest::Guest& g, uint32_t movie);
uint32_t RunScreenMovie(guest::Guest& g, uint32_t movie);
void SetScreenNodeText(guest::Guest& g, uint32_t movie, MovieNode* node, uint32_t string,
                       uint32_t value = 0);
// The scene's child `index` (under the child `group`, unless -1) back to the
// file's pose, in the live scene and the saved one.
void RestoreScreenNode(guest::Guest& g, uint32_t movie, int32_t group, int32_t index);
// The UI movie with that id (UiMovies::Find; a missing id gives the table's
// stand-in word).
uint32_t ScreenMovieById(uint32_t id);
// RaceScreens::RunMovie18 (sub_82209790): UI movie 18 run; its answer.
uint32_t RunMovie18(guest::Guest& g);
// MenuList::Init with the menus' actions (down, up, left, right, accept and
// cancel; the last two on the caller's frame, `frame_bytes` the original's).
void InitScreenList(guest::Guest& g, MenuList* list, uint32_t count, uint32_t shown,
                    uint32_t wraps, uint32_t frame_bytes);
// MenuList::Init, wrapping, with the menus' accept and cancel (on the
// caller's reserved frame) and four direction actions of the caller's.
void InitMenu(guest::Guest& g, const guest::StackFrame& frame, MenuList* list, uint32_t count,
              uint32_t shown, const uint32_t (&directions)[4]);
// InitScreenList in a frame the caller has already reserved (its original's).
void InitScreenListInFrame(guest::Guest& g, MenuList* list, uint32_t count, uint32_t shown,
                           uint32_t wraps, const guest::StackFrame& frame);

// ---- The pause menu (pause_menu.cpp)

// [0x826C7F78] (4 bytes): UI movie 4.
struct PauseMenu {
  u32_be movie;
};

// What the pause pages edit: the four HUD items (the save's game config), the
// music and effects volumes and the three controller adjustments.
struct PauseSettings {
  u32_be hud[4];
  i32_be volumes[2];  // Music, effects.
  i32_be adjust[3];   // -10 to 10.
};
GUEST_SIZE(PauseSettings, 36);

// [0x826C7F7C] (160 bytes, VirtualAlloc'd by PauseMenu::Create).
struct PauseMenuData {
  PauseSettings applied;   // From the save; the pages' OK stores it back.
  PauseSettings edited;    // The page open's values.
  PauseSettings defaults;  // Every HUD item on, the volumes 15, the adjustments 0.
  // The career figures the main page shows (pause kinds 0 to 2).
  u32_be money;       // The save's unknown_6116.
  i32_be weekday;     // The day % 7.
  i32_be day;         // At most 999.
  i32_be win_streak;  // 0 to 999.
  i32_be odometer;    // Tenths of a km, at most 9,999.
  i32_be trip;        // At most 999,999.
  u32_be kind;        // The item set (6 ids each at 0x8200C8A8).
  i32_be item_count;
  u32_be answer_page;  // What the race HUD machine reads (0 none).
  u32_be choice;  // The pages' last row: 1 OK on the HUD page, 1 the defaults on the others.
  i32_be main_selection;  // The list's selection, kept over the other pages.
  i32_be ticks;           // RunTen's count.
  u32_be no_retire;  // Open's r5: item 4 grayed.
};
GUEST_OFFSET(PauseMenuData, edited, 36);
GUEST_OFFSET(PauseMenuData, defaults, 72);
GUEST_OFFSET(PauseMenuData, money, 108);
GUEST_OFFSET(PauseMenuData, kind, 132);
GUEST_OFFSET(PauseMenuData, answer_page, 140);
GUEST_OFFSET(PauseMenuData, no_retire, 156);
GUEST_SIZE(PauseMenuData, 160);

// PauseMenu::Create, Destroy, Open (r4 the kind, r5 item 4 grayed), Update
// (the page's answer), Draw and SaveOptions (sub_8220B520, sub_8220A260,
// sub_8220D7C0, sub_8220D370, sub_8220D848, sub_8220B3D8).
void PauseMenuCreate(guest::Guest& g);
void PauseMenuDestroy(guest::Guest& g);
void PauseMenuOpen(guest::Guest& g, PauseMenu* menu, uint32_t kind, uint32_t no_retire);
uint32_t PauseMenuUpdate(guest::Guest& g);
void PauseMenuDraw(guest::Guest& g, PauseMenu* menu);
void PauseMenuSaveOptions();

// ---- The menu after a race (after_race_menu.cpp): UI movie 9

// [0x826C7FB0] (4 bytes).
struct AfterRaceScreen {
  u32_be movie;
};

// [0x826C7FB4] (24 bytes, VirtualAlloc'd by AfterRaceMenu::Create).
struct AfterRaceMenu {
  u32_be kind;  // The item set (4 ids each at 0x820100E0).
  i32_be item_count;
  u32_be no_saving;    // Open's r5: items 1 and 2 grayed.
  u32_be answer_page;  // What the race HUD machine reads (0 none).
  i32_be main_selection;  // The list's selection, kept over the replay list.
  u32_be leave_list;  // Set by the system link's results: the replay list closes.
};
GUEST_OFFSET(AfterRaceMenu, answer_page, 12);
GUEST_OFFSET(AfterRaceMenu, leave_list, 20);
GUEST_SIZE(AfterRaceMenu, 24);

// AfterRaceMenu::Create, Destroy, Open (r4 the kind, r5 items 1 and 2
// grayed), Update (the page's answer), Draw and NotOnList (1 unless the replay
// list is up) (sub_82218E98, sub_82218090, sub_82219710, sub_822199C8,
// sub_822197F0, sub_82218888).
void AfterRaceMenuCreate(guest::Guest& g);
void AfterRaceMenuDestroy(guest::Guest& g);
void AfterRaceMenuOpen(guest::Guest& g, AfterRaceScreen* screen, uint32_t kind, uint32_t no_saving);
uint32_t AfterRaceMenuUpdate(guest::Guest& g);
void AfterRaceMenuDraw(guest::Guest& g, AfterRaceScreen* screen);
bool AfterRaceMenuNotOnList();
void AfterRaceMenuClose(guest::Guest& g);  // sub_82218140

// ---- The race dialog (race_dialog.cpp): UI movie 14's question and notices

// [0x826C7FA4] (40 bytes, VirtualAlloc'd by RaceDialog::Create).
struct RaceDialog {
  i32_be choice;  // Message 13's answer: 1 the first row.
  u32_be replay;  // The replay slot AskSlot was given (0 a new one).
  u32_be saving;  // WaitDevice's: the save of `replay` has started.
  i32_be message;  // Which text, -1 none: 13 Open's question, the others the replay
                   // save's (ShowMessage's table).
  i32_be layout;   // 0 a notice, 1 a question, 2 a wait; -1 none.
  i32_be next_layout;  // OpenAnim's, once the movie ends.
  i32_be ticks;
  u32_be question_row;  // The question's row to start on.
  u32_be busy;     // Set while it is up; Answer clears it.
  u32_be closing;  // Update closes it on the next page.
};
GUEST_OFFSET(RaceDialog, message, 12);
GUEST_OFFSET(RaceDialog, question_row, 28);
GUEST_OFFSET(RaceDialog, busy, 32);
GUEST_SIZE(RaceDialog, 40);

// RaceDialog::Create, Destroy, Open (the message 0 to 5 Open's texts, the
// player whose list reads the buttons), Update (1 yes, 2 no; 0 while up),
// Draw, StartSave, ShowSaving and AskSlot (sub_82215A68, sub_822159C8,
// sub_82216828, sub_822162A8, sub_82216C00, sub_822166B0, sub_822167A8,
// sub_82216D28). AskSlot's `record` and `replay` go to StoreReplay.
void RaceDialogCreate(guest::Guest& g);
void RaceDialogDestroy(guest::Guest& g);
void RaceDialogOpen(guest::Guest& g, uint32_t message, uint32_t player);
uint32_t RaceDialogUpdate(guest::Guest& g);
void RaceDialogDraw(guest::Guest& g);
void RaceDialogStartSave(guest::Guest& g);
void RaceDialogShowSaving(guest::Guest& g);
void RaceDialogAskSlot(guest::Guest& g, uint32_t slot, uint32_t record, uint32_t replay);

// ---- The career results (career_results.cpp): UI movie 6

// A career race's prize, as RaceHudMachine::AwardPrize builds it.
struct CareerPrize {
  struct Penalty {
    f32_be factor;
    i32_be money;
  };

  u32_be result;  // 0 won, 1 tie, 2 lost.
  i32_be opponents;
  i32_be distance;
  f32_be streak_bonus;
  i32_be with_bonus;
  i32_be items;
  Penalty penalties[17];  // The race's own, then up to 16 more.
  i32_be penalty_count;   // Past the first.
  i32_be money;
};
GUEST_OFFSET(CareerPrize, penalties, 24);
GUEST_OFFSET(CareerPrize, penalty_count, 160);
GUEST_SIZE(CareerPrize, 168);

// [0x826C7FA8] (212 bytes, VirtualAlloc'd by CareerResults::Create).
struct CareerResults {
  CareerPrize prize;
  i32_be total;      // The money after the figures shown so far.
  i32_be penalties_shown;
  uint8_t unknown_176[4];
  u32_be movie;
  ScreenPages pages;  // Pages 1 to 3 wait for a button, 4 is done.
};
GUEST_OFFSET(CareerResults, total, 168);
GUEST_OFFSET(CareerResults, movie, 180);
GUEST_OFFSET(CareerResults, pages, 184);
GUEST_SIZE(CareerResults, 212);

// CareerResults::Open (the prize copied in and shown), Update (1 once done)
// and Draw (sub_82217E98, sub_82217D38, sub_82217FA0).
void CareerResultsOpen(guest::Guest& g, CareerResults* results, const CareerPrize* prize);
uint32_t CareerResultsUpdate(guest::Guest& g, CareerResults* results);
void CareerResultsDraw(guest::Guest& g, CareerResults* results);

// ---- The power graph screen (the type 6 and 7 modes') ----

// The power graph screen's data: the car's figures the texts show.
struct PowerGraphData {
  static constexpr int32_t kNoState = 21;

  u32_be movie_ready;
  i32_be next_state;  // The machine's state Update applies (kNoState none).
  i32_be figures[5];  // Nodes 10 to 14, as numbers.
  u32_be car;         // Its name strings are 1647, 1791 and 1719 + it.
  u32_be unknown_32;  // String 1935 + it.
  u32_be unknown_36;  // String 422 + it.
  u32_be unknown_40;  // String 429 + it.
  u32_be unknown_44;  // String 427 + it.
  i32_be unknown_48;
  i32_be unknown_52;
  i32_be unknown_56;
  guest::f32_be unknown_60;  // String 437's argument.
  i32_be unknown_64;
  int8_t parts[16];  // The parts' icons (shown for kinds 2 and 5).
  u32_be kind;       // Which screen opened it: its buttons and the parts row.
};
GUEST_OFFSET(PowerGraphData, car, 28);
GUEST_OFFSET(PowerGraphData, unknown_60, 60);
GUEST_OFFSET(PowerGraphData, parts, 68);
GUEST_SIZE(PowerGraphData, 88);

// The type 2 mode's spec sheet: its data block.
struct SpecSheetData {
  u32_be movie_ready;
  u32_be graph_shown;
  i32_be next_state;  // PowerGraphData::kNoState none.
  uint8_t unknown_12[4];
  // The car's figures (Type2Hub::FillSpecSheet, CarDealer::SetUpSpecSheet), as
  // PowerGraphData's from its figures on.
  i32_be figures[5];  // The distance (0 at the dealer), the weight, the spec's +76, +84 and +80.
  u32_be car;
  u32_be maker;   // String 1935 + it (the spec's byte +129).
  u32_be layout;  // The spec's byte +130.
  u32_be engine_icon;  // From the spec's engine type.
  u32_be turbo;  // 0 or 1.
  u32_be displacement;
  i32_be most_power;
  i32_be most_power_rpm;
  guest::f32_be peak_torque;  // Scaled.
  i32_be peak_rpm;
  int8_t parts[16];
  u32_be opened_by;   // 0 the hub (back or button 163 closes it), 1 (the dealer) and 2 (back or accept).
  uint8_t car_data[4];  // A CarData.
};
GUEST_OFFSET(SpecSheetData, next_state, 8);
GUEST_OFFSET(SpecSheetData, figures, 16);
GUEST_OFFSET(SpecSheetData, car, 36);
GUEST_OFFSET(SpecSheetData, peak_rpm, 72);
GUEST_OFFSET(SpecSheetData, parts, 76);
GUEST_OFFSET(SpecSheetData, opened_by, 92);
GUEST_OFFSET(SpecSheetData, car_data, 96);

// ---- Today's result (the type 9 mode)

// Today's result's data: what its texts show. Allocated 68 bytes; ReadDay
// writes up to +87, inside the page VirtualAlloc gives.
struct TodaysResultData {
  u32_be movie_set_up;
  u32_be movie_queued;  // A movie plays next (the boot mode), not the garage.
  i32_be day_counts[3];  // The day's wins and two more counts.
  guest::f32_be day_win_rate;  // Percent.
  i32_be win_streak;
  u32_be unknown_28;  // DayResults word 4832 (SetNumberText).
  i32_be career_counts[3];
  guest::f32_be career_win_rate;
  i32_be unknown_48;  // Stats +5968.
  u32_be money;
  u32_be mode;
  i32_be weekday;  // Day % 7 (string 465 + it).
  i32_be day;      // At most 999.
  u32_be name[5];  // The save's +8 to +27 (SetChildNameText).
};
GUEST_OFFSET(TodaysResultData, day_win_rate, 20);
GUEST_OFFSET(TodaysResultData, career_counts, 32);
GUEST_OFFSET(TodaysResultData, name, 68);
GUEST_SIZE(TodaysResultData, 88);

// ---- Today's event (the type 9 mode's unlocks)

// Images being loaded: each entry points at a word set once its image is in.
struct EventImageList {
  u32_be images[46];
  u32_be count;
};
GUEST_SIZE(EventImageList, 188);

// Today's event's data (VirtualAlloc'd 68 bytes; its fields reach past them,
// inside the page).
struct TodaysEventData {
  u32_be unknown_0;
  EventImageList first_images;
  EventImageList second_images;
  u32_be image_bits[2];  // The images the unlocks show (LoadImages loads them).
  SaveUnlock unlock;     // The one shown (entry -1 none yet).
  u32_be saved_textures[2];  // Movie 0's textures 9 and 8, put back on unload.
  u32_be movie_queued;       // The career's movie plays next (the boot mode).
};
GUEST_OFFSET(TodaysEventData, first_images, 4);
GUEST_OFFSET(TodaysEventData, second_images, 192);
GUEST_OFFSET(TodaysEventData, unlock, 388);
GUEST_OFFSET(TodaysEventData, saved_textures, 400);
GUEST_SIZE(TodaysEventData, 412);

// An image being loaded (Type2Hub::ImageLoaded fills it in).
struct EventImage {
  u32_be loaded;
  u32_be index;
  u32_be texture;
  u32_be unknown_12;  // The image's XPR (24 bytes).
};
GUEST_SIZE(EventImage, 16);
// Type2Hub::FreeImage (sub_82259330, type2_hub.cpp): also today's event's.
void Type2HubFreeImage(guest::Guest& g, EventImage* image);


// ---- The results screens of race kinds 1, 2, 4 and 6 (race_result_screens.cpp)

// What RaceHudMachine::ShowResults hands RaceResults::Open.
struct RaceResultsRecord {
  u32_be shown;    // Picks the named animations (2, 6 shown; 3, 7 not).
  u32_be time;     // Minutes << 16 | seconds << 10 | thousandths.
  u32_be course;   // An index into the course names (SetTexts' table).
  u32_be car_id;   // Its name is string 1719 + it.
  u32_be place;    // 0 to 10 (strings 1986 to 1989, or 1985 with the place).
};
GUEST_SIZE(RaceResultsRecord, 20);

// [0x8280DE28] (52 bytes, VirtualAlloc'd by RaceResults::Create): UI movie 7.
struct RaceResults {
  RaceResultsRecord record;
  u32_be movie;
  ScreenPages pages;  // Page 0 waits for accept or back, 1 is done.
};
GUEST_OFFSET(RaceResults, movie, 20);
GUEST_OFFSET(RaceResults, pages, 24);
GUEST_SIZE(RaceResults, 52);

// [0x8280DE2C] (40 bytes, VirtualAlloc'd by SplitResults::Create): UI movie 8,
// the results of race kinds 4 (split screen) and 6 (system link).
struct SplitResults {
  u32_be outcome;  // 0 to 2.
  u32_be mode;     // 0 to 2.
  u32_be movie;
  ScreenPages pages;  // Page 0 waits, 1 is done.
};
GUEST_OFFSET(SplitResults, movie, 8);
GUEST_OFFSET(SplitResults, pages, 12);
GUEST_SIZE(SplitResults, 40);

// RaceResults::Open (sub_8221D518), Update (1 once done; sub_8221D4B8) and
// Draw (sub_8221D358).
void RaceResultsOpen(guest::Guest& g, RaceResults* results, const RaceResultsRecord* record);
uint32_t RaceResultsUpdate(guest::Guest& g, RaceResults* results);
void RaceResultsDraw(guest::Guest& g, RaceResults* results);
// SplitResults::Open (sub_8221DBA0), Update (sub_8221DB40) and Draw (sub_8221DC30).
void SplitResultsOpen(guest::Guest& g, SplitResults* split, uint32_t outcome, uint32_t mode);
uint32_t SplitResultsUpdate(guest::Guest& g, SplitResults* split);
void SplitResultsDraw(guest::Guest& g, SplitResults* split);

// What RaceHudMachine::ShowLinkResults hands Kind6Menu::Open (24 bytes, copied
// whole).
struct Kind6Record {
  uint8_t unknown_0[4];
  u32_be time;  // Minutes << 16 | seconds << 10 | thousandths (at most 59:59.999).
  uint8_t unknown_8[16];
};
GUEST_SIZE(Kind6Record, 24);

// [0x8280DE20] (360 bytes): the kind 6 race's results menu (kind6_menu.cpp):
// the time's online ranking (upload, the board around the player), saving
// the replay, and quitting. Its main pages (the menu's) and dialog pages (a
// question, a message, a wait) run side by side. race_hud_object.cpp's
// SystemLinkFlags is the same object.
struct Kind6Menu {
  Kind6Record record;
  u32_be main_movie;      // UI movie 17.
  u32_be question_movie;  // 20
  u32_be message_movie;   // 21
  u32_be waiting_movie;   // 14
  ScreenPages pages;      // The menu's (Draw's steps, Update's pages).
  MenuCursor cursor;      // The menu's four rows.
  MenuList replay_list;   // The replay slots to save over.
  ScreenPages dialog_pages;
  MenuCursor dialog_cursor;  // The question's two rows.
  u32_be unknown_304;
  i32_be player_position;  // sub_8228E860's answer once ranked.
  i32_be board_rows;       // The board read's rows (-1 none).
  u32_be ranking_shown;
  u32_be request_started;  // A stats request is running.
  u32_be text;             // The dialog's string.
  u32_be after_message;    // What the message's accept does (MessagePage).
  u32_be answer;           // The question's: 1 yes, 2 no.
  u32_be shown;            // The menu's movie runs.
  u32_be ready;            // 1 from Create.
  u32_be waiting;          // Set while the results wait for it.
  u32_be dialog;           // The dialog up: 0 the question, 1 a message, 2 the wait, 3 none.
  u32_be done;
  u32_be cancelled;        // The upload was cancelled.
};
GUEST_OFFSET(Kind6Menu, pages, 40);
GUEST_OFFSET(Kind6Menu, cursor, 68);
GUEST_OFFSET(Kind6Menu, replay_list, 136);
GUEST_OFFSET(Kind6Menu, dialog_pages, 208);
GUEST_OFFSET(Kind6Menu, dialog_cursor, 236);
GUEST_OFFSET(Kind6Menu, player_position, 308);
GUEST_OFFSET(Kind6Menu, ready, 340);
GUEST_OFFSET(Kind6Menu, done, 352);
GUEST_SIZE(Kind6Menu, 360);
constexpr uint32_t kKind6MenuBlock = 0x8280DE20;  // [it] the menu.
constexpr uint32_t kKind6MenuMode = 0x8280DE24;   // The menu's mode (0 to 2 online, 3 offline).

// The screens' blocks VirtualAlloc'd and freed (race_screens.cpp; a free with
// none prints the game's error text): CareerResults::Create and Destroy
// (sub_82216E08, sub_82216E40), RaceResults's (sub_8221CF18, sub_8221CF50),
// SplitResults's (sub_8221D5B8, sub_8221D5F0), Kind6Menu's
// (sub_82219A78, sub_82219AD8) and the split screen pause menu's (sub_8220E5F0,
// sub_8220D9D0).
void CareerResultsCreate(guest::Guest& g);
void CareerResultsDestroy(guest::Guest& g);
void RaceResultsCreate(guest::Guest& g);
void RaceResultsDestroy(guest::Guest& g);
void SplitResultsCreate(guest::Guest& g);
void SplitResultsDestroy(guest::Guest& g);
void Kind6MenuCreate(guest::Guest& g);
void Kind6MenuDestroy(guest::Guest& g);
void SplitPauseCreate(guest::Guest& g);
void SplitPauseDestroy(guest::Guest& g);

// ---- The link's other consoles
// Xbox Live: system link peers.

// One other console (384 bytes): +8 the connection the sends take, +14 its
// player's name.
struct LinkPeer {
  uint8_t unknown_0[8];
  u32_be connection;
  uint8_t unknown_12[2];
  uint16_t name[9];  // Wide characters.
  uint8_t unknown_32[352];
};
GUEST_OFFSET(LinkPeer, name, 14);
GUEST_SIZE(LinkPeer, 384);

// [0x826B72E0]: the system link's mode.
struct SystemLinkMode {
  u32_be unknown_0;
  u32_be list_in_use;  // The link list is in use.
  uint8_t session[60];  // Cleared when the session ends (SystemLink::EndSession).
  uint8_t unknown_68[12];
  u32_be flags;  // 16: a leaderboard read (Type12Screen8::ReadWindow).
  u32_be unknown_84;
  u32_be ended;  // The session's end was sent.
};
GUEST_OFFSET(SystemLinkMode, flags, 80);
GUEST_OFFSET(SystemLinkMode, ended, 88);
constexpr uint32_t kSystemLinkMode = 0x826B72E0;

// A vector of LinkPeer ([0x826B6DC4]); without the link list, the one at
// kLinkPeerDefault stands in.
struct LinkPeers {
  u32_be unknown_0;
  u32_be begin;
  u32_be end;
};
constexpr uint32_t kLinkPeers = 0x826B6DC4;
constexpr uint32_t kLinkPeerDefault = 0x826B6DD8;

// ---- The split screen race's pause menu (split_pause_menu.cpp)

// The menu ([0x826C7F88], the race screens' split_pause_menu).
struct SplitPauseMenu {
  u32_be movie;  // UI movie 5.
};

// Its data ([0x826C7F8C], 80 bytes).
struct SplitPauseData {
  i32_be music_volume;  // Player 0's options, saved by the answer page.
  i32_be effects_volume;
  i32_be music_edit;  // The volume page's edits.
  i32_be effects_edit;
  i32_be default_music;  // 15.
  i32_be default_effects;
  u32_be unknown_24[7];
  i32_be item_count;       // The kind's items (at most six).
  u32_be answer;           // What the race HUD machine reads (0 none).
  u32_be defaults_chosen;  // The volume page's last item: 1 the defaults.
  i32_be main_selection;   // The list's selection, kept over the volume page.
  i32_be ticks;            // RunTen's count.
  u32_be second_player;    // The pause came from player 2.
  u32_be kind;             // Which item set (6 ids each at 0x8200C9C0).
};
GUEST_OFFSET(SplitPauseData, item_count, 52);
GUEST_OFFSET(SplitPauseData, defaults_chosen, 60);
GUEST_OFFSET(SplitPauseData, kind, 76);
GUEST_SIZE(SplitPauseData, 80);

// PauseMenu4::Open (sub_8220F118), Draw (sub_8220F318) and Update (sub_8220F1E0: the page's answer).
void SplitPauseOpen(guest::Guest& g, SplitPauseMenu* menu, uint32_t player, uint32_t kind);
void SplitPauseDraw(guest::Guest& g, SplitPauseMenu* menu);
uint32_t SplitPauseUpdate(guest::Guest& g);

}  // namespace game
