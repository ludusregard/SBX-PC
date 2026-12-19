// The front end's screens: the title screen and its loading screen, the save
// screen, the user info screen, the options screens, and the achievements
// (--native_front_end).

#pragma once

#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/save_data.h"

#include <initializer_list>

namespace game {

using guest::i32_be;
using guest::u32_be;

// ---- Shared by the screens (title_screen.cpp)

// The front end's screen machines' messages.
struct ScreenMessage {
  static constexpr uint32_t kTick = 0;
  static constexpr uint32_t kDraw = 1;
  static constexpr uint32_t kWaitDone = 3;  // ScreenMachine::Wait's.
  static constexpr uint32_t kClose = 4;
  static constexpr uint32_t kLeave = 5;
  static constexpr uint32_t kBackToHub = 6;
  static constexpr uint32_t kOpenUserInfo = 27;
};

// A front-end screen's state machine (ScreenMachine's layout).
struct FrontEndScreen {
  StateTable machine;
  u32_be movie_loaded;
  u32_be open_at_start;  // Set by the mode's Init: open the movie at once.
  u32_be deletes_movie;   // Unloading deletes the movie.
  u32_be kept_state;  // The location screen's state for after it leaves.
  // The type 12 (online) screens' requests to leave: Destroy picks its next
  // state by +9624 (1: state 14) and +9632 (1: state 15), and a screen ignores
  // accept while any is set.
  u32_be unknown_9624;
  u32_be unknown_9628;
  u32_be unknown_9632;
  u32_be unknown_9636;
};
GUEST_SIZE(FrontEndScreen, 9640);
GUEST_OFFSET(FrontEndScreen, kept_state, 9620);
GUEST_OFFSET(FrontEndScreen, movie_loaded, 9608);
GUEST_OFFSET(FrontEndScreen, open_at_start, 9612);
GUEST_OFFSET(FrontEndScreen, deletes_movie, 9616);
GUEST_OFFSET(FrontEndScreen, unknown_9636, 9636);

// MenuList::Init (sub_82209868) with the menus' six action words (two passed
// on the stack).
void InitMenuList(guest::Guest& g, MenuList* list, uint32_t count, uint32_t shown, uint32_t r6);
// VirtualAlloc (sub_82292DD8) of committed read-write pages, VirtualFree
// (sub_82292D70).
uint32_t AllocPages(guest::Guest& g, uint32_t bytes);
void FreePages(guest::Guest& g, uint32_t address);

template <size_t N>
void AddTransitionsOnFrame(guest::Guest& g, FrontEndScreen* screen,
                           const Transition (&transitions)[N], const FunctorSlots (&slots)[N],
                           uint32_t frame_bytes) {
  AddTransitionsOnFrame(g, &screen->machine, guest::AddressOf(screen), transitions, slots, N,
                        frame_bytes);
}

// A screen's transitions table entry: called with the transition's started
// word, true once it has ended.
using TransitionStep = bool (*)(guest::Guest& g, u32_be* started);
// The screens' Update: the running transition (from `steps`, `count` of them)
// to its end, else the movie run.
void RunTransitions(guest::Guest& g, ScreenPages* pages, UiMovie* movie,
                    const TransitionStep* steps, size_t count);

// The game's dialog text setters (the save screen's, the options' load and
// save pages') are variadic: they spill r4 to r10 into their caller's
// parameter area (kSpilledArguments into its frame, a doubleword each),
// where Strings::Format reads the string's arguments. This writes `words` at
// `args` (a native caller's: its frame reserved at the original's size,
// Local(kSpilledArguments)) and returns it. The words the game spills from
// registers a string doesn't use are left unwritten.
constexpr uint32_t kSpilledArguments = 24;
inline uint32_t SpillTextArguments(uint32_t args, std::initializer_list<uint64_t> words) {
  uint32_t address = args;
  for (const uint64_t word : words) {
    *guest::At<guest::be<uint64_t>>(address) = word;
    address += 8;
  }
  return args;
}

// ---- The title load and title screen (title_screen.cpp)

// The title load's block (68 bytes, VirtualAlloc'd by TitleLoad::Create).
struct TitleLoadData {
  u32_be unknown_0;
  i32_be ticks;       // The debug sequence's wait.
  i32_be transition;  // The one Update runs, -1 none.
  i32_be page;        // The one Draw runs, -1 none.
  u32_be started;     // The transition's started word.
  uint8_t unknown_20[48];
};
GUEST_SIZE(TitleLoadData, 68);
constexpr uint32_t kTitleLoadData = 0x8280DE38;
constexpr uint32_t kTitleLoadMovie = 46;

// The title screen's state (68 bytes, VirtualAlloc'd by TitleScreen::Create).
struct TitleScreenData {
  u32_be unknown_0;
  u32_be choice;          // The main menu's row picked: the mode the title leaves for.
  u32_be career_saved;    // A career to continue (its day and cars).
  u32_be career_cleared;  // The save's flag bit 5: the career menu's third row.
  u32_be play_intro;      // The intro and press start first, else the main menu at once.
  u32_be career_row;      // The career menu's row to start on.
  u32_be menu4_row;
  u32_be save_row_off;  // Row 5 grayed: the player's storage check (sub_8228CDD0) answered 0.
  u32_be second_pad;    // The second player's pad is connected (row 4).
  u32_be unknown_36;      // Idle ticks (the attract race after 600).
  u32_be interrupted;
  uint8_t unknown_44[24];
};
GUEST_SIZE(TitleScreenData, 68);
GUEST_OFFSET(TitleScreenData, interrupted, 40);

// [each] the object.
constexpr uint32_t kTitlePages = 0x8280DE3C;
constexpr uint32_t kTitleMenuList = 0x8280DE40;
constexpr uint32_t kTitleData = 0x8280DE44;
constexpr uint32_t kTitleCursor = 0x8280DE48;  // The fourth menu's MenuCursor.
constexpr uint32_t kTitleMovie = 0;
// Set once the title load has opened the title screen.
constexpr uint32_t kTitleOpened = 0x8262644C;

// Players::AssignController (sub_8209F7B0): `player` gets `controller`; the
// player that had it gets the one `player` had.
void AssignController(uint32_t player, uint32_t controller);

// The title load's and title screen's Inits (sub_8221EE58, sub_82221DC8).
void InitTitleLoad(guest::Guest& g, FrontEndScreen* screen);
void InitTitleScreen(guest::Guest& g, FrontEndScreen* screen);

// The title mode's (Mode::Create's type 4) block, VirtualAlloc'd by its Init
// at the mode's +848: its five screens, in the dispatcher's order options,
// controller options, title load, title, save.
struct ModeType4Block {
  static constexpr uint32_t kScreens = 5;

  FrontEndScreen options;
  FrontEndScreen controller_options;
  FrontEndScreen save_screen;
  FrontEndScreen title_load;
  FrontEndScreen title;
  u32_be shown;  // ModeType4::FindShown's: the screen started or running.
  uint8_t unknown_48204[8];
  NextMode next_mode;
};
GUEST_SIZE(ModeType4Block, 48220);
GUEST_OFFSET(ModeType4Block, title, 38560);
GUEST_OFFSET(ModeType4Block, next_mode, 48212);

// ---- The save screen (save_screen.cpp)

// The save screen's state (68 bytes, VirtualAlloc'd by SaveScreen::OnEnter).
struct SaveScreenData {
  static constexpr uint32_t kNoState = 21;
  static constexpr int32_t kNoDialog = -1;

  u32_be unknown_0;
  u32_be answer;          // What the end page posts to the mode.
  u32_be unknown_8;       // Kind 2 sets it: the replays' list loaded answers 1, else 2.
  u32_be message;         // The next message step's message.
  i32_be dialog;          // The dialog shown: 0 a question, 1 and 2 a note, -1 none (the movie held).
  u32_be dialog_after;    // The dialog once CloseDialog ends.
  i32_be wait;            // Draws on the page (the waits read the slot again after 45 or 90).
  u32_be cancelled;       // SaveScreen::Cancel's.
  u32_be next_state;      // kNoState none.
  u32_be kind;            // Which question: 0 save, 1 load, 2 to 5 the replays', 6 two players' load, 7 the controller pick.
  u32_be replay;          // The replay record loaded or saved.
  u32_be player;          // Kind 6: the player asked (0, then 1).
  u32_be question_row;    // The row the question's cursor starts on.
  u32_be picked_player;   // Kind 7's controller pick: the player whose pad was picked.
  u32_be unknown_56;
  u32_be settings_stored;  // SaveScreen::StoreSettings has run.
  uint8_t unknown_64[4];
};
GUEST_SIZE(SaveScreenData, 68);
GUEST_OFFSET(SaveScreenData, message, 12);
GUEST_OFFSET(SaveScreenData, wait, 24);
GUEST_OFFSET(SaveScreenData, kind, 36);
GUEST_OFFSET(SaveScreenData, player, 44);
GUEST_OFFSET(SaveScreenData, question_row, 48);
GUEST_OFFSET(SaveScreenData, picked_player, 52);
GUEST_OFFSET(SaveScreenData, settings_stored, 60);
// The profile settings SaveScreen::StoreSettings copies into player 0's
// options ([[0x826B659C] + 4]); their meanings are unknown.
struct ProfileSettings {
  uint8_t unknown_0[632];
  u32_be unknown_632;  // 0: options word 5 set.
  uint8_t unknown_636[36];
  u32_be unknown_672;  // 0, 1, 2: the starting view 2, 0, 1.
  uint8_t unknown_676[36];
  u32_be unknown_712;  // Swaps control map 0's buttons 2 and 3.
  uint8_t unknown_716[36];
  u32_be unknown_752;  // Swaps control map 0's buttons 1 and 9.
};
GUEST_OFFSET(ProfileSettings, unknown_632, 632);
GUEST_OFFSET(ProfileSettings, unknown_672, 672);
GUEST_OFFSET(ProfileSettings, unknown_712, 712);
GUEST_OFFSET(ProfileSettings, unknown_752, 752);

constexpr uint32_t kSaveScreenPages = 0x826C7EF4;
constexpr uint32_t kSaveScreenList = 0x826C7EF8;
constexpr uint32_t kSaveScreenData = 0x826C7EFC;
constexpr uint32_t kSaveScreenMovie = 44;

// The save screen's machines in each mode (Type2SaveScreen::Init
// sub_821A5360, Type4 sub_821A59B8, Type10 sub_821A6010, Type8 sub_821A6D38).
void InitType2SaveScreen(guest::Guest& g, FrontEndScreen* screen);
void InitType4SaveScreen(guest::Guest& g, FrontEndScreen* screen);
void InitType10SaveScreen(guest::Guest& g, FrontEndScreen* screen);
void InitType8SaveScreen(guest::Guest& g, FrontEndScreen* screen);

// ---- The options screens (options_screen.cpp)

// The options screen's and controller options' machines in each mode
// (Type2Options::Init sub_821C8340, Type4 sub_821C8998, Type8 sub_821C8FF0;
// Type2ControllerOptions::Init sub_821C6AB8, Type4 sub_821C6FA0, Type8
// sub_821C7488).
void InitType2Options(guest::Guest& g, FrontEndScreen* screen);
void InitType4Options(guest::Guest& g, FrontEndScreen* screen);
void InitType8Options(guest::Guest& g, FrontEndScreen* screen);
void InitType2ControllerOptions(guest::Guest& g, FrontEndScreen* screen);
void InitType4ControllerOptions(guest::Guest& g, FrontEndScreen* screen);
void InitType8ControllerOptions(guest::Guest& g, FrontEndScreen* screen);

// ---- The user info screen (user_info_screen.cpp)

// What the screen shows, filled by the hub before it opens the screen.
struct UserInfoData {
  static constexpr uint32_t kNoState = 21;

  u32_be loaded;
  u32_be next_state;  // The machine's state to go to on the next tick, kNoState none.
  u32_be counts[3];
  f32_be ratio;
  u32_be count_24;
  f32_be distances[2];
  u32_be count_36;
  u32_be number_40;
  PlayTime play_time;
  u32_be pair[2];
};
GUEST_SIZE(UserInfoData, 60);
GUEST_OFFSET(UserInfoData, play_time, 44);

// [each] the object (VirtualAlloc'd by UserInfo::Create).
constexpr uint32_t kUserInfoPages = 0x826C7F6C;
constexpr uint32_t kUserInfoMenu = 0x826C7F70;
constexpr uint32_t kUserInfoData = 0x826C7F74;
constexpr uint32_t kUserInfoMovie = 10;

// UserInfo::InitStates (sub_822091B0): its 12 transitions.
void InitUserInfoScreen(guest::Guest& g, FrontEndScreen* screen);

// ---- Achievements (achievements.cpp)

// The 27 achievements (.rdata 0x82011C88): ids 2 to 28 in order.
struct Achievement {
  static constexpr uint32_t kCount = 27;
  // Kind 0: data-table items beaten (ids 9 and 13 are lists).
  static constexpr uint32_t kFirstItem = 2;
  static constexpr uint32_t kNineItems = 9;
  static constexpr uint32_t kThreeItems = 13;
  static constexpr uint32_t kLastItem = 16;
  // Kind 1: a course's time beaten (id 17 + the course).
  static constexpr uint32_t kFirstCourse = 17;
  static constexpr uint32_t kLastCourse = 24;
  // Kind 2: the player's network wins.
  static constexpr uint32_t kFirstCount = 25;
  static constexpr uint32_t kLastCount = 28;

  uint32_t kind;
  uint32_t id;
};
inline constexpr Achievement kAchievements[Achievement::kCount] = {
    {0, 2},  {0, 3},  {0, 4},  {0, 5},  {0, 6},  {0, 7},  {0, 8},  {0, 9},  {0, 10},
    {0, 11}, {0, 12}, {0, 13}, {0, 14}, {0, 15}, {0, 16}, {1, 17}, {1, 18}, {1, 19},
    {1, 20}, {1, 21}, {1, 22}, {1, 23}, {1, 24}, {2, 25}, {2, 26}, {2, 27}, {2, 28}};
// Kind 2's counts by the achievement's index (.rdata 0x82011D44; 23 to 26 read).
inline constexpr uint32_t kAchievementThresholds[Achievement::kCount] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 10, 50, 100};

// The course times to beat (.rdata 0x82011D60), time words.
struct CourseTarget {
  int32_t course;
  uint32_t time;
};
inline constexpr CourseTarget kCourseTargets[] = {
    {0, 0x50000},  {1, 0x50000},  {2, 0x60000},  {3, 0x60000},
    {4, 0x37800},  {5, 0x60000},  {6, 0x107800}, {7, 0x107800}};

// The player's network wins, a word per signed-in slot (in the user table at
// 0x826B7130, + 364).
constexpr uint32_t kNetworkWins = 0x826B729C;

// What Achievements::Write hands XUserWriteAchievements, one per achievement,
// and the overlapped records (28 bytes each) it hands with them.
struct AchievementWrite {
  u32_be player;
  u32_be id;
};
GUEST_SIZE(AchievementWrite, 8);
constexpr uint32_t kAchievementWrites = 0x8280F4F8;
constexpr uint32_t kAchievementOverlapped = 0x8280F200;
constexpr uint32_t kOverlappedBytes = 28;

// Achievements::Check (sub_8228DB70) and Write (sub_8228DE18).
bool AchievementsCheck(guest::Guest& g, uint32_t kind, u32_be* earned);
void AchievementsWrite(guest::Guest& g, const u32_be* earned);

}  // namespace game
