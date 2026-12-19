// The location screen (the parking area): its reset and scene set-up
// (--native_location_screen) and its small pages, messages, transitions and pictures
// (--native_car_screens). Everything is read from guest memory on every call.

#include "game/matrix_math.h"
#include "game/location_screen.h"

#include <cstring>

#include "base/settings.h"
#include "game/camera_modes.h"
#include "game/car_spec.h"
#include "game/course_scenery.h"
#include "game/data_tables.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/model.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_event.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/scene.h"
#include "game/scene_models.h"
#include "game/strings.h"
#include "game/type2_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_location_screen, true, "Overrides", "Menus and UI",
                 "Location screen reset and scene set-up.");
SBX_SETTING_DECLARE(bool, native_car_screens);

namespace game {
namespace {

using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;

bool On() { return SBX_GET(native_car_screens); }

constexpr uint32_t kMenusMovie = 21;
constexpr uint32_t kCardMovie = 30;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only word.
constexpr uint32_t kMemRelease = 0x8000;

LocationScreen* Screen() { return TheLocationScreen(); }
ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kLocationPages)); }

// The state the machine keeps for after the leave, and the one it moves to.
void SetStates(FrontEndScreen* machine, uint32_t kept, uint32_t state) {
  machine->kept_state = kept;
  machine->machine.state = state;
}

// UiMovie::ShowNode and HideNode (sub_8211ADD0, sub_8211AE18).
void ShowNode(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  g.Call(sub_8211ADD0, movie, scene, child);
}
void HideNode(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  g.Call(sub_8211AE18, movie, scene, child);
}

// The scene the location screen draws in ([0x826B2B24]).
constexpr uint32_t kScene = 0x826B2B24;

// LocationScreen::PollSceneTeardown (sub_82225278): the scene's teardown,
// polled: once it can start (sub_820C5550) it starts (sub_820C4B80, handed
// that answer), then five polls of the scene (sub_820C93A8) before it
// answers true.
bool PollSceneTeardown(Guest& g, LocationScreen* screen) {
  const uint32_t scene = *At<u32_be>(kScene);
  if (screen->teardown_started == 0) {
    const uint32_t ready = g.Call(sub_820C5550, scene);
    if (ready == 0) {
      return false;
    }
    screen->teardown_started = 1;
    screen->teardown_polls = 5;
    g.Call(sub_820C4B80, ready);
    return false;
  }
  const int32_t left = screen->teardown_polls - 1;
  screen->teardown_polls = left;
  if (left > 0) {
    g.Call(sub_820C93A8, scene);
    return false;
  }
  screen->teardown_started = 0;
  return true;
}

// LocationScreen::HidePictures (sub_82227C30): movie 21's two picture nodes
// (scene 1, children 4 and 5) given no texture (UiMovie::SetNodeTexture,
// sub_8211A8D8) and the list's texts (children 6 to 9, 13 and 14) hidden.
void HidePictures(Guest& g) {
  UiMovie* movie = FindMovie(kMenusMovie);
  g.Call(sub_8211A8D8, movie, 1, 4, 0);  // UiMovie::SetNodeTexture
  g.Call(sub_8211A8D8, movie, 1, 5, 0);
  for (const uint32_t child : {6u, 7u, 8u, 9u, 13u, 14u}) {
    HideNode(g, movie, 1, child);
  }
}

// ---- Messages and pages

// LocationScreen::OnMessage15 and 20 (sub_82224CB0, sub_82224CD0): the page
// to show next.
void QueuePage(int32_t page) {
  Screen()->next_page = page;
  Screen()->next_transition = -1;
}

// LocationScreen::OnMessage14 (sub_82224C50): page 0, or 8 or 9 (transition
// 1) when the location menu's first word is 3 or 4.
void OnMessage14() {
  QueuePage(0);
  const int32_t choice = *At<i32_be>(*At<u32_be>(kLocationMenu));
  if (choice != 3 && choice != 4) {
    return;
  }
  Screen()->next_page = choice == 3 ? 8 : 9;
  Screen()->next_transition = 1;
}

// LocationScreen::OnMessage3 (sub_822270F0): closing; message 9 to the mode
// once page 7 has asked to leave.
void OnMessage3(FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  constexpr uint32_t kLeaving = 9;
  if (Screen()->state == 2) {
    QueueMessage(dispatcher, kLeaving);
  }
  machine->machine.state = kLeaving;
}

// LocationScreen::Page7 (sub_82227618): asks the mode to leave (message 6).
void Page7(MessageDispatcher* dispatcher) {
  Screen()->state = 2;
  QueueMessage(dispatcher, 6);
}

// LocationScreen::Page8 (sub_82225B60): the save's count for the screen's
// +852 (at most 9,999), sub_821166F0 on the save, then the leave to state 13.
void Page8(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 96);
  SaveData* save = SaveDataOf(0);
  guest::i16_be* count =
      Element<guest::i16_be>(guest::AddressOf(save), Screen()->location + 2943);
  if (*count < 9999) {
    *count = int16_t(*count + 1);
  }
  g.Call(sub_821166F0, save);
  SetStates(machine, 13, 10);
}

// LocationScreen::Page9 (sub_82225BD0): sub_821115A8 and sub_82115F18 on the
// save, then the leave to state 11.
void Page9(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 112);
  SaveData* save = SaveDataOf(0);
  g.Call(sub_821115A8, save, 0u);
  g.Call(sub_82115F18, save, -1);
  SetStates(machine, 11, 10);
}

// LocationScreen::ApplyQueuedPage (sub_8222A488): the page the messages
// queued, shown at once or through its transition; the pictures hidden when
// it's page 0.
void ApplyQueuedPage(Guest& g) {
  StackFrame frame(g.ctx, 96);
  if (Screen()->next_page == 0) {
    HidePictures(g);
  }
  const int32_t page = Screen()->next_page;
  const int32_t transition = Screen()->next_transition;
  ScreenPages* pages = Pages();
  const int32_t shown = pages->page;
  if (page != shown) {
    pages->unknown_8 = shown;
  }
  pages->pending_after = kNoPage;
  if (transition == kNoPage) {
    pages->page = page;
    pages->pending = kNoPage;
  } else {
    pages->pending = transition;
    pages->next = page;
    pages->page = kNoPage;
  }
  Screen()->next_page = -1;
  Screen()->next_transition = -1;
}

// LocationScreen::HasMoreUnlocks (sub_82225CD0): the save's unlock count is
// past the one shown.
bool HasMoreUnlocks() {
  constexpr uint32_t kUnlockCount = 117168;
  const uint32_t count = *At<u32_be>(guest::AddressOf(SaveDataOf(0)) + kUnlockCount);
  return Screen()->unknown_868 < count;
}

// LocationScreen::NextUnlockEntry (sub_82225110): on to the unlock table's
// next entry (its +8 the step); false and the entry cleared at the end.
bool NextUnlockEntry(Guest& g) {
  StackFrame frame(g.ctx, 96);
  const DataEntry56* entry = At<DataEntry56>(g.Call(
      sub_821172F8, Screen()->unlock_table, Screen()->unlock_entry));  // DataTables::Entry56
  const int32_t step = int32_t(uint32_t(entry->unknown_4[1]));
  if (step == 0) {
    Screen()->unlock_table = 0;
    Screen()->unlock_entry = 0;
    return false;
  }
  Screen()->unlock_entry = step + Screen()->unlock_entry;
  return true;
}

// ---- Pictures

// LocationScreen::PictureA and PictureB (sub_82226BE8, sub_82226C38): the
// texture of the set's picture with that id, or the set's default.
uint32_t FindPictureTexture(const LocationScreen::Pictures& set, uint32_t fallback, uint32_t id) {
  for (uint32_t i = 0; i < set.count; i++) {
    const LocationPicture* picture = At<LocationPicture>(set.pictures[i]);
    if (picture->id == id) {
      return picture->texture;
    }
  }
  return fallback;
}

// LocationScreen::IsPictureQueued (sub_82226CC8)
bool IsPictureQueued(uint32_t id) {
  const LocationScreen* screen = Screen();
  const LocationPictureQueue& queue = screen->queue_a;
  for (uint32_t i = 0; i < queue.count; i++) {
    if (queue.ids[(queue.start + i) & 31] == id) {
      return true;
    }
  }
  return false;
}

// Picture::Free (sub_82225F30): its texture record and XPR released.
void FreePicture(Guest& g, LocationPicture* picture) {
  StackFrame frame(g.ctx, 112);
  picture->loaded = 0;
  const uint32_t texture = picture->texture;
  if (texture != 0) {
    u32_be* words = At<u32_be>(texture);
    words[0] = 0;
    words[1] = 0;
    words[2] = 0;
    g.Call(sub_8258C868, texture);  // operator delete
  }
  if (picture->xpr != 0) {
    ReleaseXpr(g, &picture->xpr);
  }
  picture->texture = 0;
  picture->xpr = 0;
}

// LocationScreen::FreePictures (sub_82225F90): both sets, from the last.
void FreePictures(Guest& g, LocationScreen* screen) {
  StackFrame frame(g.ctx, 112);
  for (LocationScreen::Pictures* set : {&screen->pictures_a, &screen->pictures_b}) {
    while (set->count != 0) {
      set->count = set->count - 1;
      const uint32_t picture = set->pictures[uint32_t(set->count)];
      FreePicture(g, At<LocationPicture>(picture));
      g.Call(sub_82292D70, picture, 0u, kMemRelease);  // VirtualFree
    }
  }
}

// LocationScreen::Destroy (sub_82226040): the machine moves to the state kept
// for after the leave; the camera animations, viewports, scenery and pictures
// are freed.
void Destroy(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 96);
  machine->machine.state = machine->kept_state;
  g.Call(sub_8214EE58);  // CameraAnims::FreeAll
  ViewportsRelease(g);
  SceneryDestroy(g);
  FreePictures(g, Screen());
}

// LocationScreen::Free (sub_82225D18): once the scenery is gone
// (PollSceneTeardown), the screen's blocks freed; true then.
bool FreeScreen(Guest& g) {
  StackFrame frame(g.ctx, 144);
  if (!PollSceneTeardown(g, Screen())) {
    return false;
  }
  for (uint32_t global : {kLocationPages, kLocationMenu, kLocationMenu2, kLocationScreen,
                          kLocationMenu3, kLocationMenu4}) {
    g.Call(sub_82292D70, *At<u32_be>(global), 0u, kMemRelease);  // VirtualFree
  }
  for (uint32_t global : {kLocationPages, kLocationMenu, kLocationScreen, kLocationMenu2,
                          kLocationMenu3, kLocationMenu4}) {
    *At<u32_be>(global) = 0;
  }
  return true;
}

// FrontEndMode::NextMode (sub_8222D758): the type 5 mode's next-mode answer
// (8 bytes at `answer`): its block's once the screen is freed, else 0 (bytes
// 1 to 3 left as they were).
void ModeType5NextMode(Guest& g, NextMode* answer, uint32_t mode) {
  StackFrame frame(g.ctx, 112);
  answer->mode = 0;
  answer->change = 0;
  if (!FreeScreen(g)) {
    return;
  }
  constexpr uint32_t kModeBlock = 848;
  constexpr uint32_t kNextMode = 28928;
  const NextMode* from = At<NextMode>(*At<u32_be>(mode + kModeBlock) + kNextMode);
  // Copied as two words, bytes 1 to 3 included.
  const u32_be first = *reinterpret_cast<const u32_be*>(from);
  const u32_be second = from->mode;
  *reinterpret_cast<u32_be*>(answer) = first;
  answer->mode = second;
}

// ---- The movies

UiMovie* MenusMovie() { return FindMovie(kMenusMovie); }

// LocationScreen::RunCardMovie (sub_82226C88)
uint32_t RunCardMovie(Guest& g) {
  StackFrame frame(g.ctx, 96);
  return RunMovie(g, FindMovie(kCardMovie));
}

// LocationScreen::SetCursor and ListNode (sub_82229AC0, sub_82229B30): the
// cursor node (9, 0) or (10, 0) moved down to `row`.
void SetRowY(int32_t scene, uint32_t row) {
  UiMovieFindNode(MenusMovie(), scene, 0)->y = float(double(row));
}

// LocationScreen::SetCarColor (sub_822286F8): the card's light color.
void SetCarColor(Guest& g) {
  StackFrame frame(g.ctx, 96);
  UiMovie* movie = MenusMovie();
  SetNodeColor(g, movie, 9, 7, Screen()->light_card == 1 ? 2u : 0u);
}

// LocationScreen::KindText (sub_82225188): an opponent kind's string, from
// `base`; 0 for kinds past 7.
uint32_t KindText(int32_t kind, uint32_t base) {
  static constexpr uint32_t kFirst[8] = {0, 6893, 7283, 6897, 7443, 7062, 7192, 7586};
  if (kind < 1 || kind > 7) {
    return 0;
  }
  return base + kFirst[kind];
}

// LocationScreen::ShowArrows (sub_82229BA0): the list's up (17) and down (18)
// arrows by its row (+800) and count (+808).
void ShowArrows(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  const LocationScreen* screen = Screen();
  const int32_t count = int32_t(uint32_t(screen->opponent_count));
  if (count == 1) {
    HideNode(g, movie, -1, 17);
    HideNode(g, movie, -1, 18);
    return;
  }
  const int32_t row = int32_t(uint32_t(screen->opponent));
  if (row == 0) {
    ShowNode(g, movie, -1, 18);
    HideNode(g, movie, -1, 17);
  } else if (row == count - 1) {
    ShowNode(g, movie, -1, 17);
    HideNode(g, movie, -1, 18);
  } else {
    ShowNode(g, movie, -1, 17);
    ShowNode(g, movie, -1, 18);
  }
}

// ---- Transitions (the started word: set-up on the first call)

// LocationScreen::Transition1 (sub_82228830): the fade out; answers whether a
// fade was still running before the movie ran.
bool Transition1(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
    *started = 1;
  }
  const ScreenFades& fades = TheScreenFades();
  const bool fading = (uint32_t(fades.out_count[0]) | uint32_t(fades.in_count[0])) != 0;
  RunMovie(g, movie);
  return fading;
}

// LocationScreen::Transition18 (sub_82229938): the card's animation 53; once
// it ends the fourth menu's +24 cleared.
bool Transition18(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* menus = MenusMovie();
  UiMovie* card = FindMovie(kCardMovie);
  if (*started == 0) {
    PlayNamed(g, card, 53);
    *started = 1;
  }
  RunMovie(g, menus);
  if (RunMovie(g, card) != 0) {
    return false;
  }
  At<MenuList>(*At<u32_be>(kLocationMenu4))->unknown_24[0] = 0;
  return true;
}

// LocationScreen::Transition19 and Transition35 (sub_822299F0,
// sub_82229A58): the menus run; 19 ends with their animations, 35 at once.
bool RunMenus(Guest& g, u32_be* started, bool until_still) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    *started = 1;
  }
  const uint32_t running = RunMovie(g, movie);
  return until_still ? running == 0 : true;
}

// UpdateView's globals: the locations' camera animations (16 bytes each:
// the view's and the object's asset ids), the animation's time by the opponent menu's first
// word (.rdata), and the course view's lights: three source vectors and
// the arrays they feed (as the original's loads and stores leave them:
// each array's first three entries end up as below).
constexpr uint32_t kLocationAnimations = 0x82626478;
constexpr uint32_t kAnimationTimes = 0x82010438;
constexpr uint32_t kOne = 0x82000A20;   // .rdata 1.0
constexpr uint32_t kZero = 0x82000A24;  // .rdata 0.0
constexpr uint32_t kLightA = 0x82626610;
constexpr uint32_t kLightB = 0x82626600;
constexpr uint32_t kLightC = 0x82626620;
constexpr uint32_t kLightBCopy = 0x8264EA60;
constexpr uint32_t kLightsC = 0x8296DDB0;   // C, A, A
constexpr uint32_t kLightsOne = 0x8296DDE0;  // (1, 1, 1, 1), A, A
constexpr uint32_t kLightsOne2 = 0x8296DE10;  // (1, 1, 1, 1), A, A
constexpr uint32_t kZeroLights = 0x8296DF40;  // 16 vectors of 0.0

// A location's camera animation entry.
struct LocationAnimation {
  u32_be view;   // The parking area's camera (Transition10).
  u32_be blend;  // Blended between the opponents' times (Transition11).
  u32_be object;  // UpdateView's object matrix.
  u32_be scenery_row;  // The parking area's scenery (SceneryIndex).
};
GUEST_OFFSET(LocationAnimation, object, 8);
GUEST_OFFSET(LocationAnimation, scenery_row, 12);
GUEST_SIZE(LocationAnimation, 16);

struct Quad {
  u32_be words[4];
};

// LocationScreen::UpdateView (sub_82225918; subtick calls it directly): the
// location's camera animation's object matrix made on the 304-byte frame
// (+208, its w words 1.0 first; never read after), then the course view's
// light arrays set from the three source vectors. Keeps nothing between
// calls.
void UpdateView(Guest& g) {
  StackFrame frame(g.ctx, 304);
  const uint32_t one = *At<u32_be>(kOne);
  for (const uint32_t w : {220u, 236u, 252u, 268u}) {
    *At<u32_be>(frame.Local(w)) = one;
  }
  const uint32_t time = *Element<u32_be>(kAnimationTimes, *At<u32_be>(*At<u32_be>(kLocationMenu3)));
  const uint32_t asset = Element<LocationAnimation>(kLocationAnimations, Screen()->location)->object;
  g.Call(sub_8214F090, frame.Local(208), asset, time);  // CameraAnims::ObjectMatrix
  const Quad a = *At<Quad>(kLightA);
  const Quad b = *At<Quad>(kLightB);
  const Quad c = *At<Quad>(kLightC);
  const Quad ones = {{one, one, one, one}};
  const uint32_t zero = *At<u32_be>(kZero);
  const Quad zeros = {{zero, zero, zero, zero}};
  *At<Quad>(kLightBCopy) = b;
  const Quad firsts[3] = {c, ones, ones};
  const uint32_t arrays[3] = {kLightsC, kLightsOne, kLightsOne2};
  for (int i = 0; i < 3; i++) {
    Quad* entries = At<Quad>(arrays[i]);
    entries[0] = firsts[i];
    entries[1] = a;
    entries[2] = a;
  }
  Quad* zero_lights = At<Quad>(kZeroLights);
  for (int i = 0; i < 16; i++) {
    zero_lights[i] = zeros;
  }
}

// LocationScreen::OpponentHasCard (sub_82225200, probably): the current
// event's item for the opponent (RaceEvent::GroupItem, sub_82141B48, from
// the screen's +800 on the original's 3,120-byte frame (+80) and +804) is
// copied onto the frame (+96, 3,004 bytes); true when its halfword +88 is 4
// or 5.
bool OpponentHasCard(Guest& g) {
  StackFrame frame(g.ctx, 3120);
  *At<u32_be>(frame.Local(80)) = uint32_t(Screen()->opponent);
  const uint32_t event = guest::AddressOf(race_event::Current());
  const uint32_t item = g.Call(sub_82141B48, event, guest::AddressOf(&Screen()->group), frame.Local(80));
  g.Call(sub_8258CB90, frame.Local(96), item, 3004u);  // memcpy
  const int16_t kind = *At<guest::i16_be>(frame.Local(184));
  return kind == 4 || kind == 5;
}

// LocationScreen::Page14 (sub_822268F8): on accept (action 159), transition
// 9 to page 3, with sound 0.
void Page14(Guest& g) {
  if (MenuCursorPressed(g, At<MenuCursor>(*At<u32_be>(kLocationMenu)), 159)) {
    PlayMenuSound(g, 0);
    StartTransition(Pages(), 9, kNoPage, 3);
  }
}

// LocationScreen::LoadPicture (sub_82229D48): a picture file read from the
// archive into pages of its size (VirtualAlloc, cleared by sub_82293CF8),
// its loaded callback OnPictureLoadedA (kind 0) or B (kind 1) handed
// `owner`; other kinds allocate only.
void LoadPicture(Guest& g, uint32_t owner, uint32_t path, int32_t kind) {
  const uint32_t size = g.Call(sub_820A0860, path);
  const uint32_t buffer = g.Call(sub_82292DD8, 0u, size, 0x1000u, 4u);  // VirtualAlloc
  g.Call(sub_82293CF8, buffer, 0u, size);
  if (kind == 0 || kind == 1) {
    const uint32_t loaded = kind == 0 ? 0x82226968u : 0x82226AA8u;
    g.Call(sub_8209DF80, path, buffer, loaded, owner, 0u, 0u);  // Archive::Load
  }
}

// The location group's opponent `index` (RaceEvent::GroupItem, sub_82141B48,
// of the index written at `frame`'s `index_at` (+80 but in PoseCar), and
// +804) copied to `frame`'s `to` (3,004 bytes); its id.
int16_t CopyGroupItem(Guest& g, StackFrame& frame, uint32_t index, uint32_t to, uint32_t index_at = 80) {
  *At<u32_be>(frame.Local(index_at)) = index;
  const uint32_t event = guest::AddressOf(race_event::Current());
  const uint32_t item = g.Call(sub_82141B48, event, guest::AddressOf(&Screen()->group), frame.Local(index_at));
  g.Call(sub_8258CB90, frame.Local(to), item, 3004u);  // memcpy
  return *At<guest::i16_be>(frame.Local(to));
}

// The picked opponent's item (+800) copied to `frame`'s +96; its id.
int16_t CopyOpponentItem(Guest& g, StackFrame& frame) {
  return CopyGroupItem(g, frame, Screen()->opponent, 96);
}

// An opponent's standing in the save: 0 never met, 1 met but not won, 2 won.
int OpponentStanding(const SaveData* save, int32_t id) {
  const ItemResult& result = save->item_results[id];
  if (result.wins != 0) {
    return 2;
  }
  return result.unknown_4 == 0 && result.unknown_0 == 0 ? 0 : 1;
}

// A won opponent's rivals followed (its item already at `copy`, each rival's
// copied over it): its first listed rival, while that one was won that
// rival's first, and so on. False at one not yet won.
bool RivalsWon(Guest& g, const SaveData* save, uint32_t copy) {
  const ItemRecord* chain = At<ItemRecord>(copy);
  for (;;) {
    int listed = 0;
    while (listed < 3 && uint16_t(chain->rivals[listed]) == 0xFFFF) {
      listed++;
    }
    if (listed == 3) {
      return true;
    }
    const int32_t rival = chain->rivals[listed];
    g.Call(sub_8258CB90, copy, DataItem(rival), 3004u);  // memcpy
    if (save->item_results[rival].wins == 0) {
      return false;
    }
  }
}

// The shown location's list (SaveData's) copied onto `frame` at +96.
const SaveLocationRecord* CopyLocationRecord(Guest& g, StackFrame& frame) {
  SaveData* save = SaveDataOf(0);
  const SaveLocationRecord* record =
      Element<SaveLocationRecord>(guest::AddressOf(save->locations), Screen()->location);
  g.Call(sub_8258CB90, frame.Local(96), record, 100u);  // memcpy
  return At<SaveLocationRecord>(frame.Local(96));
}

// ---- The texts after a race (DataTables' asset 95 entries)

// The last race's entry for the human racer and the opponent's item id in it.
RaceEntry* LastRaceEntry() {
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  return RaceEntriesAt(&race->entries, -1);
}
uint32_t OpponentOf(const RaceEntry* entry) { return entry->parts[1].unknown_4; }
// The entry's result word: 1 for a win.
bool WonRace(const RaceEntry* entry) { return entry->unknown_3924 == 1; }

// The texts of `id`'s `kind` list (DataTables::Find20, sub_82117318) from the
// screen's +872 on: steps to the next (its +4 the step) and answers true;
// false and +872/+876 cleared at the end.
bool NextTextEntry(Guest& g, uint64_t id, uint32_t kind) {
  const uint32_t first = g.Call(sub_82117318, id, kind);  // DataTables::Find20
  const DataEntry20* entry =
      At<DataEntry20>(g.Call(sub_82117378, Screen()->unlock_entry + first));  // DataTables::Entry20
  const int32_t step = int32_t(uint32_t(entry->unknown_4));
  if (step == 0) {
    Screen()->unlock_table = 0;
    Screen()->unlock_entry = 0;
    return false;
  }
  Screen()->unlock_entry = Screen()->unlock_entry + step;
  return true;
}

// LocationScreen::NextResultText (sub_82224CF0): the texts of the race's
// opponent (the first entry's): list 12 after a loss, else 10 when the
// opponent was won once, 11 after; for an item of race kind 3 the wins
// counted are the last entry's opponent's. The item is copied onto the
// original's 3,120-byte frame (+80) to read it.
bool NextResultText(Guest& g) {
  StackFrame frame(g.ctx, 3120);
  const SaveData* save = SaveDataOf(0);
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  const RaceEntry* last = RaceEntriesAt(&race->entries, -1);
  const uint32_t opponent = OpponentOf(RaceEntriesAt(&race->entries, 0));
  g.Call(sub_8258CB90, frame.Local(80), DataItem(int32_t(opponent)), 3004u);  // memcpy
  const ItemRecord* item = At<ItemRecord>(frame.Local(80));
  const uint32_t counted = uint16_t(item->race_kind) == 3 ? OpponentOf(last) : opponent;
  uint32_t kind = 12;
  if (WonRace(last)) {
    kind = save->item_results[int32_t(counted)].wins == 1 ? 10 : 11;
  }
  return NextTextEntry(g, opponent, kind);
}

// LocationScreen::NextResultTextB (sub_82224E08): as NextResultText for the
// human racer's results, from the last entry's opponent: 12 after a loss,
// else 11 when it was never won, 10 after. The opponent and the list are
// picked on the first call of the game's run only and kept ([0x8280DE74],
// [0x8280DE70]; [0x8280DE78] set once); -1 has no texts.
bool NextResultTextB(Guest& g) {
  constexpr uint32_t kPicked = 0x8280DE78;
  constexpr uint32_t kPickedItem = 0x8280DE74;
  constexpr uint32_t kPickedKind = 0x8280DE70;
  StackFrame frame(g.ctx, 96);
  const SaveData* save = SaveDataOf(0);
  const RaceEntry* last = LastRaceEntry();
  if (*At<u32_be>(kPicked) == 0) {
    const uint32_t id = OpponentOf(last);
    *At<u32_be>(kPickedItem) = id;
    uint32_t kind = 12;
    if (WonRace(last)) {
      kind = save->item_results[int32_t(id)].wins == 0 ? 11 : 10;
    }
    *At<u32_be>(kPickedKind) = kind;
    *At<u32_be>(kPicked) = 1;
  }
  const uint32_t id = *At<u32_be>(kPickedItem);
  if (int32_t(id) == -1) {
    Screen()->unlock_table = 0;
    Screen()->unlock_entry = 0;
    return false;
  }
  return NextTextEntry(g, id, *At<u32_be>(kPickedKind));
}

// LocationScreen::NextOpponentText (sub_82224F28): the picked opponent's
// texts (its item copied onto the original's 6,176-byte frame at +96): 9
// while it isn't available (Items::Available, sub_82141F50), 6 before it was ever met, 7
// until it was won, else 8; 7 too for a won opponent of race kind 3 with a
// rival not yet won down its rivals (RivalsWon, copies at +3104).
bool NextOpponentText(Guest& g) {
  StackFrame frame(g.ctx, 6176);
  const SaveData* save = SaveDataOf(0);
  const int16_t id = CopyOpponentItem(g, frame);
  int standing = 0;
  uint32_t kind = 9;
  if (race_event::ItemAvailable(g, uint32_t(int32_t(id))) != 0) {
    standing = OpponentStanding(save, id);
    kind = 6 + standing;
  }
  const ItemRecord* item = At<ItemRecord>(frame.Local(96));
  if (uint16_t(item->race_kind) == 3 && standing == 2) {
    g.Call(sub_8258CB90, frame.Local(3104), frame.Local(96), 3004u);  // memcpy
    if (!RivalsWon(g, save, frame.Local(3104))) {
      kind = 7;
    }
  }
  return NextTextEntry(g, uint64_t(int64_t(id)), kind);
}

// ---- Movie 21's set-up

// LocationScreen::ShowPictures (sub_82227B40): movie 21's picture nodes
// (scene 1): 4 and 5 given texture 0, 6 and 7 texture 1 (UiMovie::
// SetNodeTexture, sub_8211A8D8); 6 and 7 shown, the list's texts (8, 9, 13
// and 14) hidden.
void ShowPictures(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  g.Call(sub_8211A8D8, movie, 1, 4, 0);  // UiMovie::SetNodeTexture
  g.Call(sub_8211A8D8, movie, 1, 6, 1);
  g.Call(sub_8211A8D8, movie, 1, 5, 0);
  g.Call(sub_8211A8D8, movie, 1, 7, 1);
  ShowNode(g, movie, 1, 6);
  ShowNode(g, movie, 1, 7);
  for (const uint32_t child : {8u, 9u, 13u, 14u}) {
    HideNode(g, movie, 1, child);
  }
}

// UiMovie::SetText (sub_8211C3C8) of a string with no arguments.
void SetText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint64_t string) {
  g.Call(sub_8211C3C8, movie, scene, child, string);
}

// LocationScreen::ResetMovie (sub_8222A838): movie 21 back to its pose and
// its animations finished; the location's name (370 + it) and the mode's
// (128 + the save's mode) texts; scene 9's menu texts (children 5 to 9);
// unless the card is lit with the location menu on 2, the menu's highlight
// (named 13 + its choice) played and looped; the pictures shown.
void ResetMovie(Guest& g) {
  StackFrame frame(g.ctx, 192);
  UiMovie* movie = MenusMovie();
  static constexpr uint32_t kMenuTexts[5] = {138, 139, 111, 140, 141};
  ResetPose(g, movie);
  FinishMovie(g, movie);
  const SaveData* save = SaveDataOf(0);
  SetText(g, movie, -1, 35, uint64_t(uint32_t(Screen()->location)) + 370);
  SetText(g, movie, -1, 36, uint64_t(uint32_t(save->mode)) + 128);
  for (uint32_t i = 0; i < 5; i++) {
    SetText(g, movie, 9, i + 5, kMenuTexts[i]);
  }
  const uint32_t choice = *At<u32_be>(*At<u32_be>(kLocationMenu));
  if (Screen()->light_card == 0 || choice != 2) {
    PlayNamed(g, movie, int32_t(choice + 13));
    LoopLastStarted(g, movie);
  }
  ShowPictures(g);
}

// LocationScreen::OnMessage6 (sub_82227058): both movies' animations
// finished; deleted when the machine deletes its movies (+9616), and the
// movie marked unloaded.
void OnMessage6(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 112);
  FinishMovie(g, MenusMovie());
  FinishMovie(g, FindMovie(kCardMovie));
  if (machine->deletes_movie != 0) {
    DeleteMovie(g, kMenusMovie);
    DeleteMovie(g, kCardMovie);
    machine->movie_loaded = 0;
  }
}

// LocationScreen::Page11 (sub_82225C30): the picked opponent's race: its
// item (RaceEvent::GroupItem, sub_82141B48, of +800 on the original's
// 3,136-byte frame (+80) and +804) copied onto the frame (+96, 3,004
// bytes), sub_821115A8 (1) and sub_82115F18 (the item's id) on the save, the
// race data's camera flag 16 set, then the leave to state 11.
void Page11(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 3136);
  SaveData* save = SaveDataOf(0);
  const int16_t id = CopyOpponentItem(g, frame);
  g.Call(sub_821115A8, save, 1u);
  g.Call(sub_82115F18, save, int32_t(id));
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  race->camera_flags = race->camera_flags | 16;
  SetStates(machine, 11, 10);
}

// LocationScreen::Transition34 and Transition31 (sub_8222ACB0,
// sub_8222AE90): animation 98; once the movie is done, the movie reset (31:
// and the card's color set). Done with the movie.
bool CloseCard(Guest& g, u32_be* started, bool set_color) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 98);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    ResetMovie(g);
    if (set_color) {
      SetCarColor(g);
    }
  }
  return done;
}

// ---- Pages (r3 the dispatcher)

MenuCursor* Cursor(uint32_t global) { return At<MenuCursor>(*At<u32_be>(global)); }

// LocationScreen::Page1 (sub_82226570): the location list: accept (sound 0)
// to page 2 through transition 7, back (sound 2) to page 0 through 5; the
// cursor moved (sound 4), transition 6 back to page 1.
void Page1(Guest& g) {
  StackFrame frame(g.ctx, 112);
  MenuCursorUpdate(g, Cursor(kLocationMenu2));
  if (MenuCursorPressed(g, Cursor(kLocationMenu2), kMenuAccept)) {
    PlayMenuSound(g, 0);
    StartTransition(Pages(), 7, kNoPage, 2);
  } else if (MenuCursorPressed(g, Cursor(kLocationMenu2), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), 5, kNoPage, 0);
  }
  if (Cursor(kLocationMenu2)->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 6, kNoPage, 1);
  }
}

// LocationScreen::Page2 (sub_82227278): an entry's text (scene 4, child 2)
// with up and down locked: accept (sound 0) shows its next page
// (UiMovie::RevealText, sub_8211DA40); with none left, the lock is lifted
// and transition 8 goes back to page 1; else the more sign (scene 4, child
// 0) follows whether a page is still to come (sub_8211DA98).
void Page2(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = MenusMovie();
  Cursor(kLocationMenu2)->up_down_locked = 1;
  MenuCursorUpdate(g, Cursor(kLocationMenu2));
  if (!MenuCursorPressed(g, Cursor(kLocationMenu2), kMenuAccept)) {
    return;
  }
  PlayMenuSound(g, 0);
  if (g.Call(sub_8211DA40, movie, 4, 2) == 0) {  // UiMovie::RevealText
    Cursor(kLocationMenu2)->up_down_locked = 0;
    StartTransition(Pages(), 8, kNoPage, 1);
  } else if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
    ShowNode(g, movie, 4, 0);
  } else {
    HideNode(g, movie, 4, 0);
  }
}

// LocationScreen::Page6 (sub_82227528): the card: accept or back (sound 0)
// to page 5 through transition 18; message 5 to the mode on every call.
void Page6(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  MenuCursorUpdate(g, Cursor(kLocationMenu4));
  if (MenuCursorPressed(g, Cursor(kLocationMenu4), kMenuAccept) ||
      MenuCursorPressed(g, Cursor(kLocationMenu4), kMenuCancel)) {
    PlayMenuSound(g, 0);
    StartTransition(Pages(), 18, kNoPage, 5);
  }
  QueueMessage(dispatcher, 5);
}

// ---- More transitions

// LocationScreen::Transition27 (sub_82228758): the opponent's item copied
// onto the original's 3,136-byte frame, named animation 6, and scene 5's
// child 1 the item's text: 6,093 + its entry in the table of 20-byte
// entries (DataTables::Find20 of the id and 9, sub_82117318; Entry20,
// sub_82117378, is called on it too). Done with the movie.
bool Transition27(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 3136);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    const int16_t id = CopyOpponentItem(g, frame);
    PlayNamed(g, movie, 6);
    const int32_t entry = int32_t(g.Call(sub_82117318, int32_t(id), 9u));  // DataTables::Find20
    g.Call(sub_82117378, entry);  // DataTables::Entry20
    SetText(g, movie, 5, 1, uint64_t(int64_t(entry) + 6093));
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// LocationScreen::Transition13 (sub_8222C2B8): named animation 97 and the
// live scene's animation 15; once the movie is done, the third menu's
// up-down lock lifted, animation 13 played and looped and the arrows shown.
// Done with the movie.
bool Transition13(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 97);
    PlayMovie(g, movie, 15);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    Cursor(kLocationMenu3)->up_down_locked = 0;
    PlayMovie(g, movie, 13);
    LoopLastStarted(g, movie);
    ShowArrows(g);
  }
  return done;
}

// LocationScreen::Page3 (sub_82226660): the opponents: accept (sound 0) to
// page 4 through transition 12, back (sound 2) to page 0 through 10; left or
// right to the next opponent (sound 4, transition 11 back to page 3) unless
// already at that end (sound 3).
void Page3(Guest& g) {
  StackFrame frame(g.ctx, 112);
  MenuCursorUpdate(g, Cursor(kLocationMenu3));
  if (MenuCursorPressed(g, Cursor(kLocationMenu3), kMenuAccept)) {
    PlayMenuSound(g, 0);
    StartTransition(Pages(), 12, kNoPage, 4);
  } else if (MenuCursorPressed(g, Cursor(kLocationMenu3), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), 10, kNoPage, 0);
  }
  const int32_t side = Cursor(kLocationMenu3)->side;
  if (side != 1 && side != -1) {
    return;
  }
  const LocationScreen* screen = Screen();
  const int32_t opponent = int32_t(uint32_t(screen->opponent));
  const int32_t end = side == 1 ? int32_t(uint32_t(screen->opponent_count) - 1) : 0;
  if (opponent == end) {
    PlayMenuSound(g, 3);
    return;
  }
  PlayMenuSound(g, 4);
  StartTransition(Pages(), 11, kNoPage, 3);
}

// LocationScreen::Page5 (sub_822267A0): the opponent's menu: accept on 0
// (sound 0) to page 11 through transition 1; on 1, when the opponent has a
// card (sound 0), to page 6 through 17, else sound 3; on 2 (sound 0) or back
// (sound 2), to page 3 through 9. The cursor moved (sound 4): transition 16
// back to page 5.
void Page5(Guest& g) {
  StackFrame frame(g.ctx, 112);
  MenuCursorUpdate(g, Cursor(kLocationMenu4));
  if (MenuCursorPressed(g, Cursor(kLocationMenu4), kMenuAccept)) {
    const uint32_t choice = uint32_t(Cursor(kLocationMenu4)->row);
    if (choice == 0) {
      PlayMenuSound(g, 0);
      StartTransition(Pages(), 1, kNoPage, 11);
    } else if (choice == 1) {
      if (OpponentHasCard(g)) {
        PlayMenuSound(g, 0);
        StartTransition(Pages(), 17, kNoPage, 6);
      } else {
        PlayMenuSound(g, 3);
      }
    } else if (choice == 2) {
      PlayMenuSound(g, 0);
      StartTransition(Pages(), 9, kNoPage, 3);
    }
  } else if (MenuCursorPressed(g, Cursor(kLocationMenu4), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), 9, kNoPage, 3);
  }
  if (Cursor(kLocationMenu4)->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 16, kNoPage, 5);
  }
}

// LocationScreen::Page4 (sub_82227368): an opponent's text (scene 5, child
// 1): accept (sound 0) shows its next page (UiMovie::RevealText); with none
// left, the opponent's item copied onto the original's 3,136-byte frame and,
// while NextOpponentText has another text, +888 set and
// transition 9 then 12 back to page 4; else +888 cleared and page 5 through
// transition 14 when the item is available (Items::Available), else page 3
// through 9. With pages left, the more sign (scene 5, child 0) follows
// HasMoreText. Back is read but does nothing.
void Page4(Guest& g) {
  StackFrame frame(g.ctx, 3136);
  UiMovie* movie = MenusMovie();
  MenuCursorUpdate(g, Cursor(kLocationMenu3));
  if (!MenuCursorPressed(g, Cursor(kLocationMenu3), kMenuAccept)) {
    MenuCursorPressed(g, Cursor(kLocationMenu3), kMenuCancel);
    return;
  }
  PlayMenuSound(g, 0);
  if (g.Call(sub_8211DA40, movie, 5, 1) != 0) {  // UiMovie::RevealText
    if (g.Call(sub_8211DA98, movie, 5, 1) != 0) {  // UiMovie::HasMoreText
      ShowNode(g, movie, 5, 0);
    } else {
      HideNode(g, movie, 5, 0);
    }
    return;
  }
  const int16_t id = CopyOpponentItem(g, frame);
  if (NextOpponentText(g)) {
    Screen()->unknown_888 = 1;
    StartTransition(Pages(), 9, 12, 4);
    return;
  }
  Screen()->unknown_888 = 0;
  if (race_event::ItemAvailable(g, uint32_t(int32_t(id))) != 0) {
    StartTransition(Pages(), 14, kNoPage, 5);
  } else {
    StartTransition(Pages(), 9, kNoPage, 3);
  }
}

// ---- Small transitions (batch 1)

// A fade still running (either count of layer 0), read before the movie runs.
bool Fading() {
  const ScreenFades& fades = TheScreenFades();
  return (uint32_t(fades.out_count[0]) | uint32_t(fades.in_count[0])) != 0;
}

// UiMovie::SetPictureTexture (sub_8211AC78): a picture node's texture.
void SetPictureTexture(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t texture) {
  g.Call(sub_8211AC78, movie, scene, child, texture);
}

// The two pictures with id `picture` on movie 21's scene 6: child 1 from
// the first set, child 0 from the second.
void ShowPicturePair(Guest& g, UiMovie* movie, uint32_t picture) {
  const LocationScreen* screen = Screen();
  SetPictureTexture(g, movie, 6, 1, FindPictureTexture(screen->pictures_a, screen->unknown_544[0], picture));
  SetPictureTexture(g, movie, 6, 0, FindPictureTexture(screen->pictures_b, screen->unknown_544[1], picture));
}

// An Entry56's two pictures (by its +16).
void ShowEntryPictures(Guest& g, UiMovie* movie, const DataEntry56* entry) {
  ShowPicturePair(g, movie, entry->unknown_4[3]);
}

// LocationScreen::ShowUnlockEntry (sub_82228458): the next unlock to show
// (the save's, from +868): its Entry56 kept in +876/+872, its title (4, 1:
// string 4,651 + the entry's +12) and text (4, 2: 6,858 + the entry
// number), its pictures, +868 counted on and the more sign (4, 0)
// following HasMoreText. Nothing once all are shown.
void ShowUnlockEntry(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = MenusMovie();
  SaveData* save = SaveDataOf(0);
  const uint32_t shown = Screen()->unknown_868;
  if (shown >= save->unknown_117168) {
    return;
  }
  const SaveUnlock& unlock = save->unlocks[shown];
  const DataEntry56* entry =
      At<DataEntry56>(g.Call(sub_821172F8, unlock.table, unlock.entry));  // DataTables::Entry56
  Screen()->unlock_table = unlock.table;
  Screen()->unlock_entry = unlock.entry;
  SetText(g, movie, 4, 1, uint64_t(uint32_t(entry->unknown_4[2])) + 4651);
  SetText(g, movie, 4, 2, uint64_t(uint32_t(unlock.entry)) + 6858);
  ShowEntryPictures(g, movie, entry);
  Screen()->unknown_868 = Screen()->unknown_868 + 1;
  if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
    ShowNode(g, movie, 4, 0);
  } else {
    HideNode(g, movie, 4, 0);
  }
}

// LocationScreen::ShowListEntry (sub_82228B20): the location's list (its
// record copied onto the original's 288-byte frame at +96): the eight rows'
// nodes hidden (scene 10 nodes 5 on, scene -1 nodes 27 and 19 on), then
// each entry's row shown with its name (string 4,651 + its +12) and mark
// (19 on, hidden once the save marks the entry 2); the selected row's
// (kLocationMenu2) pictures shown.
void ShowListEntry(Guest& g) {
  StackFrame frame(g.ctx, 288);
  UiMovie* movie = MenusMovie();
  SaveData* save = SaveDataOf(0);
  const SaveLocationRecord* record = CopyLocationRecord(g, frame);
  for (uint32_t row = 0; row < 8; row++) {
    HideNode(g, movie, 10, 5 + row);
    HideNode(g, movie, -1, 27 + row);
    HideNode(g, movie, -1, 19 + row);
  }
  const uint32_t count = record->count;
  for (uint32_t row = 0; row < count; row++) {
    const SaveLocationEntry& listed = record->entries[row];
    const DataEntry56* entry =
        At<DataEntry56>(g.Call(sub_821172F8, listed.table, listed.entry));  // DataTables::Entry56
    const bool marked = save->entry_marks[listed.table][listed.entry] == 2;
    ShowNode(g, movie, 10, 5 + row);
    ShowNode(g, movie, -1, 27 + row);
    if (row == uint32_t(Cursor(kLocationMenu2)->row)) {
      ShowEntryPictures(g, movie, entry);
    }
    if (!marked) {
      ShowNode(g, movie, -1, 19 + row);
    } else {
      HideNode(g, movie, -1, 19 + row);
    }
    SetText(g, movie, 10, 5 + row, uint64_t(uint32_t(entry->unknown_4[2])) + 4651);
  }
}

// UiMovie::ResetNode (sub_8211A3B0)
void ResetNode(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  g.Call(sub_8211A3B0, movie, scene, child);
}

// LocationScreen::Transition8 (sub_8222B6E0): page 2 back to the list: node
// (-1, 11) reset, the list's entry shown, animation 10, the list's named
// animation (52 + its row) played and looped, the pictures shown. Done with
// the movie.
bool Transition8(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetNode(g, movie, -1, 11);
    ShowListEntry(g);
    PlayMovie(g, movie, 10);
    PlayNamed(g, movie, Cursor(kLocationMenu2)->row + 52);
    LoopLastStarted(g, movie);
    ShowPictures(g);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// LocationScreen::Transition24 (sub_8222ABE0; also transition 26): a 60-pass
// fade out and named animation 98; done once no fade ran before the movie's
// run, and then the movie reset and the card's color set.
bool Transition24(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ScreenFadesFadeOut(60, 0, 0, 0, 0);
    PlayNamed(g, movie, 98);
    *started = 1;
  }
  const bool done = !Fading();
  RunMovie(g, movie);
  if (done) {
    ResetMovie(g);
    SetCarColor(g);
  }
  return done;
}

// LocationScreen::Transition3 (sub_8222AFD0): page 0's back: named
// animations 24 and 23 finished, the cursor at 160, the location menu's
// highlight moved from the previous row's (13 + it) to the row's, played
// and looped, and text (0, 0) the row's hint (574 to 578, a table on the
// frame as the original) with its scroll restarted. Always done.
bool Transition3(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = MenusMovie();
  const uint32_t hints = frame.Local(96);
  for (uint32_t i = 0; i < 5; i++) {
    *Element<u32_be>(hints, i) = 574 + i;
  }
  if (*started == 0) {
    FinishNamed(g, movie, 24);
    FinishNamed(g, movie, 23);
    SetRowY(9, 160);
    const MenuCursor* menu = Cursor(kLocationMenu);
    const int32_t row = menu->row;
    FinishNamed(g, movie, menu->previous_row + 13);
    PlayNamed(g, movie, row + 13);
    LoopLastStarted(g, movie);
    SetText(g, movie, 0, 0, *Element<u32_be>(hints, uint32_t(Cursor(kLocationMenu)->row)));
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// LocationScreen::Transition29 (sub_8222AAC8): page 13 back to 0: a 30-pass
// fade in, animation 0, the pictures hidden; done once no fade ran before
// the movie's run, and then text (0, 0) 574 scrolling (sub_8211C6C0: delay
// 300, speed 1.0; UiMovie::SetTextScroll) and the card's color set.
bool Transition29(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ScreenFadesFadeIn(30, 0, 0, 0, 0);
    PlayMovie(g, movie, 0);
    HidePictures(g);
    *started = 1;
  }
  const bool done = !Fading();
  RunMovie(g, movie);
  if (done) {
    SetText(g, movie, 0, 0, 574);
    g.ctx.f1.f64 = double(*At<f32_be>(kOne));
    g.Call(sub_8211C6C0, movie, 0, 0, 300);
    g.Call(sub_8211C740, movie, 0, 0, 1);  // UiMovie::SetTextScroll
    SetCarColor(g);
  }
  return done;
}

// LocationScreen::Transition25 (sub_8222AD50): to page 13: the unlock's
// entry shown, named animation 5 restarted and looped, a 60-pass fade in,
// named 95, the pictures hidden. Waits for the fade, then for the movie;
// then page 13 shown at once (no transition after).
bool Transition25(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ShowUnlockEntry(g);
    FinishNamed(g, movie, 5);
    PlayNamed(g, movie, 5);
    LoopLastStarted(g, movie);
    ScreenFadesFadeIn(60, 0, 0, 0, 0);
    PlayNamed(g, movie, 95);
    HidePictures(g);
    *started = 1;
  }
  if (Fading() || RunMovie(g, movie) != 0) {
    return false;
  }
  ScreenPages* pages = Pages();
  if (pages->page != 13) {
    pages->unknown_8 = pages->page;
  }
  pages->pending = kNoPage;
  pages->page = 13;
  pages->pending_after = kNoPage;
  return true;
}

// ---- After a race: the results' and unlocks' texts (text (4, 2))

// The unlocks made by the last career day still to show.
u32_be& UnlockCount() { return SaveDataOf(0)->unknown_117168; }

// The text pages' common step: accept (sound 0) reveals text (4, 2)'s next
// page (UiMovie::RevealText); with pages left the more sign (4, 0) follows
// HasMoreText and this answers false; true when the text is done.
bool RevealResultText(Guest& g, UiMovie* movie) {
  if (!MenuCursorPressed(g, Cursor(kLocationMenu), kMenuAccept)) {
    return false;
  }
  PlayMenuSound(g, 0);
  if (g.Call(sub_8211DA40, movie, 4, 2) == 0) {  // UiMovie::RevealText
    return true;
  }
  if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
    ShowNode(g, movie, 4, 0);
  } else {
    HideNode(g, movie, 4, 0);
  }
  return false;
}

// LocationScreen::Page15 (sub_82227678): the human racer's results: once a
// text is done, the next (transition 24 then 32, page 15); at the end the
// unlocks (24 then 25, page 13) or, with none, page 0 (24 then 29).
void Page15(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (!RevealResultText(g, movie)) {
    return;
  }
  if (NextResultTextB(g)) {
    StartTransition(Pages(), 24, 32, 15);
  } else if (UnlockCount() == 0) {
    StartTransition(Pages(), 24, 29, 0);
  } else {
    StartTransition(Pages(), 24, 25, 13);
  }
}

// LocationScreen::Page12 (sub_822277D0): the race's results: once a text is
// done, the next (transition 34 then 33, page 12); at the end the unlocks
// (24 then 25, page 13) or, with none, page 8 (24) when +820 is set, else
// page 0 (24 then 29).
void Page12(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (!RevealResultText(g, movie)) {
    return;
  }
  if (NextResultText(g)) {
    StartTransition(Pages(), 34, 33, 12);
  } else if (UnlockCount() != 0) {
    StartTransition(Pages(), 24, 25, 13);
  } else if (Screen()->unknown_820 != 0) {
    StartTransition(Pages(), 24, kNoPage, 8);
  } else {
    StartTransition(Pages(), 24, 29, 0);
  }
}

// LocationScreen::Page13 (sub_82227978): the unlocks: once a text is done,
// the entry's next part (transition 31 then 30) or the next unlock (26 then
// 25), both to page 13; after the last, page 8 (26) when +820 is set, else
// page 0 (26 then 29), and the unlocks cleared (the one shown and the
// save's count).
void Page13(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (!RevealResultText(g, movie)) {
    return;
  }
  if (NextUnlockEntry(g)) {
    StartTransition(Pages(), 31, 30, 13);
    return;
  }
  if (HasMoreUnlocks()) {
    StartTransition(Pages(), 26, 25, 13);
    return;
  }
  if (Screen()->unknown_820 != 0) {
    StartTransition(Pages(), 26, kNoPage, 8);
  } else {
    StartTransition(Pages(), 26, 29, 0);
  }
  Screen()->unknown_868 = 0;
  UnlockCount() = 0;
}


// LocationScreen::ShowOpponentPictures (sub_82228CD8): the opponents' row
// of pictures (movie 21's scene 14, children 0 to 6): all hidden, then one
// shown per opponent of the group (+808 of them, each item copied onto the
// original's 6,224-byte frame at +128) with its node (7, 13, 19, 25, 31, 37
// or 0, a table at +96) given texture 0 (never met), 1 (met) or 2 (won); a
// won opponent of race kind 3 with a rival not yet won down its rivals
// (RivalsWon, copies at +3136) gets texture 1 again.
void ShowOpponentPictures(Guest& g) {
  StackFrame frame(g.ctx, 6224);
  UiMovie* movie = MenusMovie();
  const SaveData* save = SaveDataOf(0);
  const uint32_t nodes = frame.Local(96);
  const uint32_t node_table[7] = {7, 13, 19, 25, 31, 37, 0};
  for (uint32_t i = 0; i < 7; i++) {
    *Element<u32_be>(nodes, i) = node_table[i];
  }
  for (uint32_t child = 0; child < 7; child++) {
    HideNode(g, movie, 14, child);
  }
  for (uint32_t i = 0; i < Screen()->opponent_count; i++) {
    const int16_t id = CopyGroupItem(g, frame, i, 128);
    ShowNode(g, movie, 14, i);
    const int standing = OpponentStanding(save, id);
    const uint32_t node = *Element<u32_be>(nodes, i);
    g.Call(sub_8211A8D8, movie, 14, node, standing);  // UiMovie::SetNodeTexture
    const ItemRecord* item = At<ItemRecord>(frame.Local(128));
    if (uint16_t(item->race_kind) != 3 || standing != 2) {
      continue;
    }
    g.Call(sub_8258CB90, frame.Local(3136), frame.Local(128), 3004u);  // memcpy
    if (!RivalsWon(g, save, frame.Local(3136))) {
      g.Call(sub_8211A8D8, movie, 14, node, 1);  // UiMovie::SetNodeTexture
    }
  }
}

// LocationScreen::Transition28 (sub_8222AF30): movie 21 reset, the
// opponents' pictures shown and named animation -1 played (with 11 next);
// the card's color set once the movie is done. Always done.
bool Transition28(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetMovie(g);
    ShowOpponentPictures(g);
    PlayNamed(g, movie, -1, 11);
    *started = 1;
  }
  if (RunMovie(g, movie) == 0) {
    SetCarColor(g);
  }
  return true;
}

// LocationScreen::Transition0 (sub_8222A988): back to the location menu:
// the cursor at 80 when leaving (+816 set), animation 0; once the movie is
// done, text (0, 0) 576 when leaving, else 574 (the location's list is
// copied onto the original's 240-byte frame at +96 first and not used),
// scrolling (sub_8211C6C0: delay 300, speed 1.0; UiMovie::SetTextScroll),
// the card's color set and the pictures hidden.
bool Transition0(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 240);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    if (Screen()->leaving != 0) {
      SetRowY(9, 80);
    }
    PlayMovie(g, movie, 0);
    *started = 1;
  }
  if (RunMovie(g, movie) != 0) {
    return false;
  }
  uint32_t text = 576;
  if (Screen()->leaving == 0) {
    CopyLocationRecord(g, frame);
    text = 574;
  }
  SetText(g, movie, 0, 0, text);
  g.ctx.f1.f64 = double(*At<f32_be>(kOne));
  g.Call(sub_8211C6C0, movie, 0, 0, 300);
  g.Call(sub_8211C740, movie, 0, 0, 1);  // UiMovie::SetTextScroll
  SetCarColor(g);
  HidePictures(g);
  return true;
}

// The opponent card's entries (LocationCardAnimation) by location and offset.
constexpr uint32_t kCardEntries = 0x826264D8;  // Writable data.

// LocationScreen::ShowCard (sub_822296A8): movie 30's card set up for the
// picked opponent (its item copied onto the original's 3,232-byte frame at
// +96), by its location's card entry (location x 2 + the item's location
// offset): every row hidden (scene 2's nodes 1 to 27 with their children 6
// to 9, scene 3's 6 to 32) and the rows' named animations (0 to 26)
// finished; the headings set (scene 3's 55 to 58: strings 403, 402, 408 and
// 409); the entry's rows shown, its animation played and looped (with a card
// (OpponentHasCard) also the node 6, the entry's text and its second rows and
// animation); the entry's mark shown on its row; named animations 39 to 50
// finished.
void ShowCard(Guest& g) {
  StackFrame frame(g.ctx, 3232);
  UiMovie* card = FindMovie(kCardMovie);
  CopyOpponentItem(g, frame);
  const ItemRecord* item = At<ItemRecord>(frame.Local(96));
  const LocationCardAnimation* entry = Element<LocationCardAnimation>(
      kCardEntries, Screen()->location * 2 + uint32_t(int32_t(item->location_offset)));
  const int32_t first = entry->first_named;
  const int32_t second = entry->second_named;
  const bool has_card = OpponentHasCard(g);
  for (uint32_t k = 0; k < 27; k++) {
    MovieNode* row = UiMovieFindNode(card, 2, int32_t(k + 1));
    row->visible = 0;
    for (uint32_t child = 6; child < 10; child++) {
      Child(reinterpret_cast<MovieGroup*>(row), child)->visible = 0;
    }
    FinishNamed(g, card, int32_t(k));
  }
  for (int32_t k = 0; k < 27; k++) {
    UiMovieFindNode(card, 3, k + 6)->visible = 0;
  }
  SetText(g, card, 3, 55, 403);
  SetText(g, card, 3, 56, 402);
  SetText(g, card, 3, 57, 408);
  SetText(g, card, 3, 58, 409);
  if (has_card) {
    ShowNode(g, card, -1, 6);
    SetText(g, card, -1, 12, entry->card_text);
    ShowNode(g, card, 2, uint32_t(first + 1));
    ShowNode(g, card, 2, uint32_t(second + 1));
    ShowNode(g, card, 3, uint32_t(first + 6));
    ShowNode(g, card, 3, uint32_t(second + 6));
  } else {
    ShowNode(g, card, 2, uint32_t(first + 1));
    ShowNode(g, card, 3, uint32_t(first + 6));
  }
  PlayNamed(g, card, entry->first_named);
  LoopLastStarted(g, card);
  if (has_card) {
    PlayNamed(g, card, entry->second_named);
    LoopLastStarted(g, card);
  }
  MovieNode* row = UiMovieFindNode(card, 2, first + 1);
  Child(reinterpret_cast<MovieGroup*>(row), entry->mark_child)->visible = 1;
  for (int32_t k = 0; k < 12; k++) {
    FinishNamed(g, card, 39 + k);
  }
}

// LocationScreen::Transition17 (sub_8222C5A8): the opponent's card opened:
// its item copied onto the original's 3,152-byte frame (+96), the card set
// up (ShowCard), movie 30's
// named animation 52 and then its location's (LocationCardAnimation),
// looped. Both movies run; once the card's is done the fourth menu's up
// and down are locked.
bool Transition17(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 3152);
  UiMovie* movie = MenusMovie();
  UiMovie* card = FindMovie(kCardMovie);
  if (*started == 0) {
    CopyOpponentItem(g, frame);
    const ItemRecord* item = At<ItemRecord>(frame.Local(96));
    const uint32_t entry = Screen()->location * 2 + uint32_t(int32_t(item->location_offset));
    ShowCard(g);
    PlayNamed(g, card, 52);
    PlayNamed(g, card, Element<LocationCardAnimation>(kCardEntries, entry)->named);
    LoopLastStarted(g, card);
    *started = 1;
  }
  RunMovie(g, movie);
  if (RunMovie(g, card) != 0) {
    return false;
  }
  Cursor(kLocationMenu4)->up_down_locked = 1;
  return true;
}

// ---- Page 0: the location menu

// LocationScreen::Page0 (sub_8222A520): the location menu. Accept (action
// 159) on row 0 opens the location's list (transition 4, page 1) when it
// has entries (copied onto the original's 224-byte frame at +96), else sound
// 3; row 1 the opponents (9, page 3, +800 cleared); row
// 2 the leave (transition 1, page 7, +816 set) unless the card is lit (sound
// 3); rows 3 and 4 movie 16's dialog (texts 30 or 31, 2 and 3; its cursor 1),
// message 10 to the mode, page 10 at once and the pictures shown. Back (158)
// moves the cursor to row 4 (sound 2, transition 3 to page 0); a move plays
// sound 4 (transition 2 to page 0). Sound 0 on the others.
void Page0(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 224);
  MenuCursor* menu = Cursor(kLocationMenu);
  MenuCursorUpdate(g, menu);
  if (MenuCursorPressed(g, Cursor(kLocationMenu), kMenuAccept)) {
    switch (uint32_t(Cursor(kLocationMenu)->row)) {
      case 0: {
        if (CopyLocationRecord(g, frame)->count == 0) {
          PlayMenuSound(g, 3);
          return;
        }
        StartTransition(Pages(), 4, kNoPage, 1);
        break;
      }
      case 1:
        Screen()->opponent = 0;
        StartTransition(Pages(), 9, kNoPage, 3);
        break;
      case 2:
        if (Screen()->light_card != 0) {
          PlayMenuSound(g, 3);
          return;
        }
        Screen()->leaving = 1;
        StartTransition(Pages(), 1, kNoPage, 7);
        break;
      case 3:
      case 4: {
        const bool row3 = Cursor(kLocationMenu)->row == 3;
        UiMovie* dialog = FindMovie(16);
        SetText(g, dialog, -1, 0, row3 ? 30 : 31);
        SetText(g, dialog, 1, 3, 2);
        SetText(g, dialog, 1, 4, 3);
        dialog->cursor = 1;
        QueueMessage(dispatcher, 10);
        ShowPage(Pages(), 10);
        PlayMenuSound(g, 0);
        ShowPictures(g);
        return;
      }
      default:
        return;
    }
    PlayMenuSound(g, 0);
    return;
  }
  if (MenuCursorPressed(g, Cursor(kLocationMenu), kMenuCancel)) {
    PlayMenuSound(g, 2);
    MenuCursor* back = Cursor(kLocationMenu);
    const int32_t row = back->row;
    back->row = 4;
    back->previous_row = row;
    StartTransition(Pages(), 3, kNoPage, 0);
    return;
  }
  if (Cursor(kLocationMenu)->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 2, kNoPage, 0);
  }
}

// ---- Loading and unloading

// LocationScreen::Unload (sub_82227158): the machine to state 7; movie 21's
// picture nodes (6, 1) and (6, 0) given back the set defaults and the movie
// finished and deleted, movie 30 finished and deleted; the archive's queued
// loads cancelled, the scenery unloaded and message 4 queued.
void UnloadScreen(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 128);
  machine->machine.state = 7;
  if (UiMovie* movie = MenusMovie()) {
    FinishMovie(g, movie);
    SetPictureTexture(g, movie, 6, 1, Screen()->unknown_544[0]);
    SetPictureTexture(g, movie, 6, 0, Screen()->unknown_544[1]);
    DeleteMovie(g, kMenusMovie);
  }
  if (UiMovie* card = FindMovie(kCardMovie)) {
    FinishMovie(g, card);
    DeleteMovie(g, kCardMovie);
  }
  g.Call(sub_8209DCB0, 1u);  // Archive::CancelQueued
  SceneryUnload(g, At<SceneryManager>(uint32_t(Screen()->scenery)));
  QueueMessage(dispatcher, ScreenMessage::kClose);
}

// LocationScreen::OnPictureLoadedA and B (sub_82226968, sub_82226AA8): the
// archive's callback for a picture file: a picture made in its own pages
// (VirtualAlloc), its XPR made from the file (XPR::Create) and its texture
// record from the XPR's first texture and its size; its id taken from the
// front of the set's queue, the file freed, and the picture added to the
// set.
void OnPictureLoaded(Guest& g, uint32_t file, LocationScreen::Pictures* set,
                     LocationPictureQueue* queue) {
  struct LevelDescription {
    uint8_t unknown_0[24];
    u32_be width;
    u32_be height;
  };
  StackFrame frame(g.ctx, 160);
  const uint32_t address = g.Call(sub_82292DD8, 0u, 16u, 0x1000u, 4u);  // VirtualAlloc
  LocationPicture* picture = At<LocationPicture>(address);
  picture->loaded = 0;
  picture->id = 0xFFFFFFFF;
  picture->texture = 0;
  picture->xpr = 0;
  const uint32_t xpr = g.Call(sub_8258C000, 24u);  // operator new
  if (xpr != 0) {
    XprConstruct(At<XPR>(xpr));
  }
  picture->xpr = xpr;
  g.Call(sub_8257C880, xpr, file);  // XPR::Create (wrapped)
  const uint32_t record = g.Call(sub_8258C000, 12u);  // operator new
  if (record != 0) {
    MovieTexture* texture = At<MovieTexture>(record);
    texture->texture = 0;
    texture->width = 0;
    texture->height = 0;
  }
  picture->texture = record;
  const uint32_t texture = g.Call(sub_8257CA30, uint32_t(picture->xpr), 0u);  // XPR::GetTexture
  MovieTexture* texture_record = At<MovieTexture>(uint32_t(picture->texture));
  texture_record->texture = texture;
  queue->count = queue->count - 1;
  const uint32_t front = queue->start;
  queue->start = front + 1;
  picture->id = queue->ids[front & 31];
  const uint32_t description = frame.Local(80);
  g.Call(sub_822A3160, uint32_t(texture_record->texture), 0u, description);  // Texture::GetLevelDesc
  At<MovieTexture>(uint32_t(picture->texture))->width = uint32_t(At<LevelDescription>(description)->width);
  At<MovieTexture>(uint32_t(picture->texture))->height = uint32_t(At<LevelDescription>(description)->height);
  g.Call(sub_82292D70, file, 0u, kMemRelease);  // VirtualFree
  picture->loaded = 1;
  set->pictures[set->count] = address;
  set->count = set->count + 1;
}


// LocationScreen::Transition30 (sub_82228590): the unlock kept in
// +876/+872 shown again (its title, text and pictures, as ShowUnlockEntry),
// named animation 5 restarted and looped, named 95, the pictures hidden;
// once the movie is done, the more sign (4, 0) following HasMoreText.
bool Transition30(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    const int32_t number = Screen()->unlock_entry;
    const DataEntry56* entry = At<DataEntry56>(
        g.Call(sub_821172F8, uint32_t(Screen()->unlock_table), number));  // DataTables::Entry56
    SetText(g, movie, 4, 1, uint64_t(uint32_t(entry->unknown_4[2])) + 4651);
    SetText(g, movie, 4, 2, uint64_t(uint32_t(Screen()->unlock_entry)) + 6858);
    ShowEntryPictures(g, movie, entry);
    FinishNamed(g, movie, 5);
    PlayNamed(g, movie, 5);
    LoopLastStarted(g, movie);
    PlayNamed(g, movie, 95);
    HidePictures(g);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
      ShowNode(g, movie, 4, 0);
    } else {
      HideNode(g, movie, 4, 0);
    }
  }
  return done;
}

// LocationScreen::ResetView (sub_82225310): the parking area's camera back
// to its start: its words 0, 0, 1, 0, 1, its four points at (0, 0, 0, 1),
// roll and zoom 0, and both matrices identity (each built on the
// original's frame, +144, and copied with memcpy).
void ResetView(Guest& g, LocationView* view) {
  StackFrame frame(g.ctx, 240);
  const Vector origin = {0.0f, 0.0f, 0.0f, 1.0f};
  view->unknown_0[0] = 0;
  view->unknown_0[1] = 0;
  view->unknown_0[3] = 0;
  view->unknown_0[4] = 1;
  view->unknown_0[2] = 1;
  view->eye = origin;
  view->target = origin;
  view->unknown_64 = origin;
  view->unknown_80 = origin;
  view->unknown_96[0] = 0.0f;
  view->unknown_96[1] = 0.0f;
  view->roll = 0.0f;
  view->zoom = 0.0f;
  Matrix* identity = At<Matrix>(frame.Local(144));
  identity->right = {1.0f, 0.0f, 0.0f, 0.0f};
  identity->up = {0.0f, 1.0f, 0.0f, 0.0f};
  identity->forward = {0.0f, 0.0f, 1.0f, 0.0f};
  identity->position = {0.0f, 0.0f, 0.0f, 1.0f};
  g.Call(sub_8258CB90, &view->unknown_112, identity, 64u);  // memcpy (wrapped)
  g.Call(sub_8258CB90, &view->unknown_176, identity, 64u);  // memcpy (wrapped)
}


// LocationScreen::ShowOpponentSpecs (sub_82229C60): the picked opponent's
// item (+800) copied onto the original's 3,152-byte frame (+96); its car's
// spec (Params::GetCarSpec) gives scene 12's three spec nodes their texts
// (UiMovie::SetNodeText, sub_8211C9B0): node 9 string 1,935 + the spec's
// byte +769, node 10 1,647 + the car id, node 11 1,719 + the car id.
void ShowOpponentSpecs(Guest& g) {
  StackFrame frame(g.ctx, 3152);
  UiMovie* movie = MenusMovie();
  CopyOpponentItem(g, frame);
  const uint32_t car = At<ItemRecord>(frame.Local(96))->build.car_id;
  const CarSpec* spec = CarSpecOf(car);
  MovieNode* kind_node = UiMovieFindNode(movie, 12, 9);
  MovieNode* name_node = UiMovieFindNode(movie, 12, 10);
  MovieNode* maker_node = UiMovieFindNode(movie, 12, 11);
  g.Call(sub_8211C9B0, movie, kind_node, uint32_t(spec->block2.unknown_129) + 1935);  // UiMovie::SetNodeText
  g.Call(sub_8211C9B0, movie, name_node, car + 1647);   // UiMovie::SetNodeText
  g.Call(sub_8211C9B0, movie, maker_node, car + 1719);  // UiMovie::SetNodeText
}

// The pose record on a transition's frame (+128): two points at (0, 0, 0,
// 1), roll and zoom 0.
AnimView* StartPose(StackFrame& frame) {
  AnimView* pose = At<AnimView>(frame.Local(128));
  pose->target = {0.0f, 0.0f, 0.0f, 1.0f};
  pose->eye = {0.0f, 0.0f, 0.0f, 1.0f};
  pose->roll = 0.0f;
  pose->zoom = 0.0f;
  return pose;
}

// The parking area's camera from a pose.
void SetViewPose(const AnimView* pose) {
  LocationView& view = Screen()->view;
  view.eye = pose->eye;
  view.target = pose->target;
  view.roll = pose->roll;
  view.zoom = pose->zoom;
}

// The parking area's camera set from the location's view animation at
// `time` (CameraAnims::Evaluate onto the pose at `frame`'s +128).
void PoseViewFromAnimation(Guest& g, StackFrame& frame, uint32_t time) {
  AnimView* pose = StartPose(frame);
  const uint32_t asset = Element<LocationAnimation>(kLocationAnimations, Screen()->location)->view;
  g.Call(sub_8214EFE0, pose, asset, time);  // CameraAnims::Evaluate
  SetViewPose(pose);
}

// LocationScreen::Transition10 (sub_8222BC78): back to the menus: the movie
// reset, the pictures and the list's arrows (17, 18) hidden, named 13
// finished, text (0, 0) 575 with its scroll restarted, the cursor at 40,
// the camera at its view animation's frame 0 and animation 0 played. Done
// with the movie, and then the card's color set.
bool Transition10(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 208);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetMovie(g);
    HidePictures(g);
    HideNode(g, movie, -1, 18);
    HideNode(g, movie, -1, 17);
    g.Call(sub_8211DFF8, movie, -1, 13);  // UiMovie::Finish
    SetText(g, movie, 0, 0, 575);
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    SetRowY(9, 40);
    PoseViewFromAnimation(g, frame, 0);
    PlayMovie(g, movie, 0);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    SetCarColor(g);
  }
  return done;
}


// LocationScreen::Transition4 (sub_8222B300): to the location's list: the
// pose reset and the movie's animations finished, the pictures shown,
// animation 1 played, named 103 played and looped, the list's entry shown
// and its row's highlight (named 52 + the row) played and looped, text
// (0, 0) 579 with its scroll restarted and the camera at its view
// animation's frame 1. Done with the movie.
bool Transition4(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 208);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetPose(g, movie);
    FinishMovie(g, movie);
    ShowPictures(g);
    PlayMovie(g, movie, 1);
    PlayNamed(g, movie, 103);
    LoopLastStarted(g, movie);
    ShowListEntry(g);
    PlayNamed(g, movie, Cursor(kLocationMenu2)->row + 52);
    LoopLastStarted(g, movie);
    SetText(g, movie, 0, 0, 579);
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    PoseViewFromAnimation(g, frame, 1);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// LocationScreen::Transition5 (sub_8222B4E8): the location's list back to
// the menus: the movie reset, the pictures hidden, text (0, 0) 574 with its
// scroll restarted, animation 0 played and the camera at its view
// animation's frame 0. Once the movie is done: the list's node at row 0,
// its cursor reset over the list's rows (+812), named 103 finished and the
// card's color set.
bool Transition5(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 224);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetMovie(g);
    HidePictures(g);
    SetText(g, movie, 0, 0, 574);
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    PlayMovie(g, movie, 0);
    PoseViewFromAnimation(g, frame, 0);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    SetRowY(10, 0);
    ResetCursor(Cursor(kLocationMenu2), int32_t(Screen()->list_count) - 1, true);
    FinishNamed(g, movie, 103);
    SetCarColor(g);
  }
  return done;
}

// A move of a menu's cursor over rows 0 to `last_row` (40 apart in
// `scene`): a wrap from the first row to the last moves the cursor node to
// the last row, one from the last to the first back to row 0; any other
// move plays its arrow's named animation.
void MoveCursorNode(Guest& g, UiMovie* movie, const MenuCursor* cursor, int32_t scene,
                    int32_t last_row, int32_t up, int32_t down) {
  if (cursor->previous_row == 0 && cursor->row == last_row) {
    SetRowY(scene, uint32_t(last_row * 40));
  } else if (cursor->row == 0 && cursor->previous_row == last_row) {
    SetRowY(scene, 0);
  } else if (cursor->moved == 1) {
    PlayNamed(g, movie, down);
  } else if (cursor->moved == -1) {
    PlayNamed(g, movie, up);
  }
}

// LocationScreen::Transition6 (sub_8222B7C0): a move in the location's
// list: the arrows' animations (62 up, 63 down) finished, the list's node
// moved (MoveCursorNode, scene 10), the highlight moved from the previous
// row's (named 52 + it) to the row's, played and looped; the row's entry's
// pictures shown (the list's record copied onto the original's frame, +96) and
// named 9 restarted. Always done.
bool Transition6(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 256);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 62);
    FinishNamed(g, movie, 63);
    const int32_t rows = int32_t(Screen()->list_count);
    MoveCursorNode(g, movie, Cursor(kLocationMenu2), 10, rows - 1, 62, 63);
    const MenuCursor* cursor = Cursor(kLocationMenu2);
    const int32_t row = cursor->row;
    FinishNamed(g, movie, cursor->previous_row + 52);
    PlayNamed(g, movie, row + 52);
    LoopLastStarted(g, movie);
    const SaveLocationRecord* record = CopyLocationRecord(g, frame);
    const SaveLocationEntry& listed = record->entries[Cursor(kLocationMenu2)->row];
    const DataEntry56* entry =
        At<DataEntry56>(g.Call(sub_821172F8, listed.table, listed.entry));  // DataTables::Entry56
    ShowEntryPictures(g, movie, entry);
    FinishNamed(g, movie, 9);
    PlayNamed(g, movie, 9);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// LocationScreen::Transition16 (sub_8222C3B0): a move in the opponent
// menu (three rows): the arrows' animations (23 up, 24 down) finished, the
// cursor moved (MoveCursorNode, scene 9); the highlight (named 13 + the row) moved from the previous
// row to the row; text (0, 0) the row's hint (580 to 582; 592 for the
// middle row when the opponent has no card) with its scroll restarted.
// With no card the middle row isn't highlighted and node (9, 6) is colored
// 2. Always done.
bool Transition16(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 23);
    FinishNamed(g, movie, 24);
    MoveCursorNode(g, movie, Cursor(kLocationMenu4), 9, 2, 23, 24);
    const int32_t previous = Cursor(kLocationMenu4)->previous_row + 13;
    const int32_t highlight = Cursor(kLocationMenu4)->row + 13;
    const bool has_card = OpponentHasCard(g);
    const uint32_t hints[3] = {580, has_card ? 581u : 592u, 582};
    const uint32_t hint = hints[Cursor(kLocationMenu4)->row];
    FinishNamed(g, movie, previous);
    if (has_card) {
      PlayNamed(g, movie, highlight);
      LoopLastStarted(g, movie);
    } else {
      if (Cursor(kLocationMenu4)->row != 1) {
        PlayNamed(g, movie, highlight);
        LoopLastStarted(g, movie);
      }
      SetNodeColor(g, movie, 9, 6, 2);
    }
    SetText(g, movie, 0, 0, hint);
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// With no card (OpponentHasCard) the opponent menu's middle row (node
// (9, 6)) is colored 2.
void GrayCardRow(Guest& g, UiMovie* movie) {
  if (!OpponentHasCard(g)) {
    SetNodeColor(g, movie, 9, 6, 2);
  }
}

// LocationScreen::Transition14 (sub_8222C0C0): into the opponent menu: its
// cursor reset over three wrapping rows, the rows' texts (scene 9's
// children 5 to 7: 487 to 489), the cursor node at row 0, the highlights
// (named 13 to 17) finished, text (0, 0) 580 with its scroll restarted,
// animation 11 played and the pictures shown. Each pass grays the card row
// when there is no card; once the animation has ended the first row's
// highlight (named 13) is played and looped.
bool Transition14(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 176);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetCursor(Cursor(kLocationMenu4), 2, true);
    constexpr uint32_t kRowTexts[3] = {487, 488, 489};
    for (uint32_t row = 0; row < 3; row++) {
      SetText(g, movie, 9, 5 + row, kRowTexts[row]);
    }
    SetRowY(9, 0);
    for (int32_t row = 0; row < 5; row++) {
      FinishNamed(g, movie, 13 + row);
    }
    SetText(g, movie, 0, 0, 580);
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    GrayCardRow(g, movie);
    PlayMovie(g, movie, 11);
    ShowPictures(g);
    *started = 1;
  }
  GrayCardRow(g, movie);
  const bool done = RunUiMovie(g, movie) == 0;
  if (done) {
    PlayNamed(g, movie, 13);
    LoopLastStarted(g, movie);
    GrayCardRow(g, movie);
  }
  return done;
}

// LocationScreen::Transition2 (sub_8222B0E8): a move in the location menu
// (five rows): the arrows' animations (24 down, 23 up) finished, the cursor
// moved (MoveCursorNode, scene 9), the previous row's highlight (named 13 +
// it) finished. With the card lit on row 2: named 37 played and finished,
// 38 played backwards with the next and finished, and text (0, 0) 589;
// otherwise text (0, 0) the row's hint (574 to 578) and the row's
// highlight played and looped. The text's scroll restarted. Always done.
bool Transition2(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 24);
    FinishNamed(g, movie, 23);
    MoveCursorNode(g, movie, Cursor(kLocationMenu), 9, 4, 23, 24);
    const MenuCursor* cursor = Cursor(kLocationMenu);
    const int32_t highlight = cursor->row + 13;
    FinishNamed(g, movie, cursor->previous_row + 13);
    if (Screen()->light_card == 1 && Cursor(kLocationMenu)->row == 2) {
      PlayNamed(g, movie, 37);
      FinishNamed(g, movie, 37);
      PlayNamed(g, movie, 38, 1, 1);
      FinishNamed(g, movie, 38);
      SetText(g, movie, 0, 0, 589);
    } else {
      static constexpr uint32_t kHints[5] = {574, 575, 576, 577, 578};
      SetText(g, movie, 0, 0, kHints[Cursor(kLocationMenu)->row]);
      PlayNamed(g, movie, highlight);
      LoopLastStarted(g, movie);
    }
    g.Call(sub_8211C7C8, movie, 0, 0);  // UiMovie::RestartTextScroll
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}


// LocationScreen::Transition7 (sub_822288E0): a list entry chosen (the
// location's list copied onto the original's 288-byte frame, +96): the
// entry marked chosen in the copy and in the save (its +0 word 1), and its
// mark set to 2 if it wasn't (the entry's item flag then set:
// ItemFlags::Set of its +48 and +52); for tables 2 to 7 the save's
// stats halfword +6028 cleared. The row's highlight (named 52 + it)
// finished, animation 8 played, the entry's title (4, 1: string 4,651 +
// its +12) and kind text (4, 2: KindText), the more sign (4, 0) hidden,
// named 5 restarted and looped, the pictures hidden. Once the movie is
// done: the row's mark node (19 + it) hidden and the more sign shown if
// text (4, 2) has more.
bool Transition7(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 288);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    SaveData* save = SaveDataOf(0);
    CopyLocationRecord(g, frame);
    SaveLocationRecord* copy = At<SaveLocationRecord>(frame.Local(96));
    const int32_t row = Cursor(kLocationMenu2)->row;
    SaveLocationEntry& listed = copy->entries[row];
    const uint32_t table = listed.table;
    const int32_t number = listed.entry;
    const DataEntry56* entry =
        At<DataEntry56>(g.Call(sub_821172F8, table, number));  // DataTables::Entry56
    listed.unknown_0 = 1;
    const int32_t chosen_row = Cursor(kLocationMenu2)->row;
    Element<SaveLocationRecord>(guest::AddressOf(save->locations), Screen()->location)
        ->entries[chosen_row]
        .unknown_0 = 1;
    u32_be& mark = save->entry_marks[table][number];
    bool newly_marked = false;
    if (mark != 2) {
      mark = 2;
      newly_marked = true;
    }
    if (table - 2 <= 5) {
      save->stats.days_closed = 0;
    }
    if (newly_marked) {
      g.Call(sub_821129B0, save, uint32_t(entry->unknown_4[11]), uint32_t(entry->unknown_4[12]));  // ItemFlags::Set
    }
    const uint32_t kind_text = KindText(int32_t(table), uint32_t(number));
    FinishNamed(g, movie, Cursor(kLocationMenu2)->row + 52);
    PlayMovie(g, movie, 8);
    SetText(g, movie, 4, 1, uint64_t(uint32_t(entry->unknown_4[2])) + 4651);
    SetText(g, movie, 4, 2, kind_text);
    HideNode(g, movie, 4, 0);
    FinishNamed(g, movie, 5);
    PlayNamed(g, movie, 5);
    LoopLastStarted(g, movie);
    HidePictures(g);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    HideNode(g, movie, -1, uint32_t(Cursor(kLocationMenu2)->row + 19));
    if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
      ShowNode(g, movie, 4, 0);
    }
  }
  return done;
}

// The more sign (4, 0) shown while text (4, 2) has more (UiMovie::HasMoreText).
void ShowMoreSign(Guest& g, UiMovie* movie) {
  if (g.Call(sub_8211DA98, movie, 4, 2) != 0) {  // UiMovie::HasMoreText
    ShowNode(g, movie, 4, 0);
  } else {
    HideNode(g, movie, 4, 0);
  }
}

// The result texts' first page (Transition32 and 33): `opponent`'s `kind`
// list's entry at +872 (DataTables::Find20, Entry20) gives the title (4, 1:
// string 4,651 + its +12) and the text (4, 2: 6,093 + +872, plus the list's
// first entry when `text_from_list`); the more sign (4, 0) hidden, the
// entry's pictures (by its +16) shown and named 5 restarted and looped.
void ShowResultTitle(Guest& g, UiMovie* movie, uint32_t opponent, uint32_t kind, bool text_from_list) {
  const uint32_t first = g.Call(sub_82117318, uint64_t(opponent), kind);  // DataTables::Find20
  const DataEntry20* entry =
      At<DataEntry20>(g.Call(sub_82117378, Screen()->unlock_entry + first));  // DataTables::Entry20
  uint64_t text = uint64_t(uint32_t(Screen()->unlock_entry)) + 6093;
  if (text_from_list) {
    text = uint64_t(uint32_t(Screen()->unlock_entry + first)) + 6093;
  }
  SetText(g, movie, 4, 2, text);
  SetText(g, movie, 4, 1, uint64_t(uint32_t(entry->unknown_12[0])) + 4651);
  HideNode(g, movie, 4, 0);
  ShowPicturePair(g, movie, entry->unknown_12[1]);
  FinishNamed(g, movie, 5);
  PlayNamed(g, movie, 5);
  LoopLastStarted(g, movie);
}

// A won opponent's list: 10 (and +820 set for items of kinds 3 to 5) or 11.
uint32_t WonListKind(const ItemRecord* item, bool first_win) {
  if (!first_win) {
    return 11;
  }
  if (item->kind == 3 || item->kind == 4 || item->kind == 5) {
    Screen()->unknown_820 = 1;
  }
  return 10;
}

// LocationScreen::Transition32 (sub_82227CF8): the race's result texts
// begun: the last entry's opponent's item copied onto the original's
// 3,168-byte frame (+96); its list 12 after a loss, else 11 when the
// opponent was never won, else 10 (WonListKind); its first page shown
// (ShowResultTitle), a 60-pass fade in, named 95, the pictures hidden.
// Done once the movie has run and no fade runs, and then the more sign
// set.
bool Transition32(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 3168);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    const SaveData* save = SaveDataOf(0);
    const uint32_t opponent = OpponentOf(LastRaceEntry());
    g.Call(sub_8258CB90, frame.Local(96), DataItem(int32_t(opponent)), 3004u);  // memcpy
    const ItemRecord* item = At<ItemRecord>(frame.Local(96));
    uint32_t kind = 12;
    if (WonRace(LastRaceEntry())) {
      kind = WonListKind(item, save->item_results[int32_t(opponent)].wins != 0);
    }
    ShowResultTitle(g, movie, opponent, kind, false);
    ScreenFadesFadeIn(60, 0, 0, 0, 0);
    PlayNamed(g, movie, 95);
    HidePictures(g);
    *started = 1;
  }
  RunMovie(g, movie);
  const bool done = !Fading();
  if (done) {
    ShowMoreSign(g, movie);
  }
  return done;
}

// LocationScreen::Transition33 and Transition23 (sub_822281F8,
// sub_82227F50): as Transition32 for the race's first entry's opponent
// (copied onto the frame, +96), with the wins counted for the last entry's
// opponent when the item's race kind is 3: list 12 after a loss, else 10
// when won once, else 11; the text number counts the list's first entry.
// 23 adds a 60-pass fade in and waits for it before running the movie.
// Done with the movie, and then the more sign set.
bool OpponentResultTexts(Guest& g, u32_be* started, bool fade) {
  StackFrame frame(g.ctx, 3168);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    const SaveData* save = SaveDataOf(0);
    RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
    const RaceEntry* last = RaceEntriesAt(&race->entries, -1);
    const uint32_t opponent = OpponentOf(RaceEntriesAt(&race->entries, 0));
    g.Call(sub_8258CB90, frame.Local(96), DataItem(int32_t(opponent)), 3004u);  // memcpy
    const ItemRecord* item = At<ItemRecord>(frame.Local(96));
    const uint32_t counted = uint16_t(item->race_kind) == 3 ? OpponentOf(last) : opponent;
    uint32_t kind = 12;
    if (WonRace(last)) {
      kind = WonListKind(item, save->item_results[int32_t(counted)].wins == 1);
    }
    ShowResultTitle(g, movie, opponent, kind, true);
    if (fade) {
      ScreenFadesFadeIn(60, 0, 0, 0, 0);
    }
    PlayNamed(g, movie, 95);
    HidePictures(g);
    *started = 1;
  }
  if (fade && Fading()) {
    return false;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    ShowMoreSign(g, movie);
  }
  return done;
}


constexpr uint32_t kBlendPasses = 0x82000D54;  // .rdata 30.0

// The opponent's kind text (the item's kind byte): 483 none, 485 a rival,
// 484 kind 2, 486 kinds 3 to 5.
uint32_t OpponentKindText(int8_t kind) {
  switch (kind) {
    case 1: return 485;
    case 2: return 484;
    case 3:
    case 4:
    case 5: return 486;
    default: return 483;
  }
}

// The race kind's text: 481 kind 2, 482 kind 3, 480 kinds 4 and 5, else 479.
uint32_t RaceKindText(int16_t race_kind) {
  switch (race_kind) {
    case 2: return 481;
    case 3: return 482;
    case 4:
    case 5: return 480;
    default: return 479;
  }
}

// The opponent's item results' mark (movie 21's node 17 texture entry):
// 2 won, 1 raced (its words +4 or +0 set), 0 never raced.
uint32_t ResultMark(const ItemResult* result) {
  if (result->wins != 0) {
    return 2;
  }
  return result->unknown_4 != 0 || result->unknown_0 != 0 ? 1 : 0;
}

MoviePicture* PictureOf(MovieNode* node) { return At<MoviePicture>(guest::AddressOf(node)); }

const ItemResult* ItemResultOf(const SaveData* save, int32_t id) {
  return Element<ItemResult>(guest::AddressOf(save->item_results), uint32_t(id));
}

// LocationScreen::ShowOpponentInfo (sub_82228F10): the picked opponent's
// item (copied to the 6,240-byte frame's +128) shown in movie 21's scene 12:
// its race kind (child 6), category (4; 1712 for a rival), kind (7) and name
// (8) texts, its rivals' names (scene 13, children 5 to 7) and its results'
// mark (17); its category's picture (child 14, or 15 with the item's id -
// 310 for categories 48 and 49). For race kind 3 the rivals' chain is
// followed (each first rival's item copied to +3136, its id kept in the -1
// table at +96 and shown from child 5 on), and a won opponent whose chain
// has a rival not yet won shows mark 1.
void ShowOpponentInfo(Guest& g) {
  StackFrame frame(g.ctx, 6240);
  const SaveData* save = SaveDataOf(0);
  UiMovie* movie = MenusMovie();
  CopyGroupItem(g, frame, Screen()->opponent, 128);
  const ItemRecord* item = At<ItemRecord>(frame.Local(128));
  const int16_t id = item->id;
  const int8_t category = item->category;
  const int8_t kind = item->kind;
  const int16_t race_kind = item->race_kind;
  i32_be* chain = At<i32_be>(frame.Local(96));
  for (int i = 0; i < 5; i++) {
    chain[i] = -1;
  }
  const int64_t category_text = kind == 1 ? 1712 : int64_t(category) + 5300;
  SetText(g, movie, 12, 6, RaceKindText(race_kind));
  SetText(g, movie, 12, 4, uint64_t(category_text));
  SetText(g, movie, 12, 7, OpponentKindText(kind));
  SetText(g, movie, 12, 8, uint64_t(int64_t(id) + 4651));

  bool followed_chain = false;
  HideNode(g, movie, -1, 13);
  for (uint32_t child = 5; child < 8; child++) {
    HideNode(g, movie, 13, child);
  }
  const auto first_rival = [](const ItemRecord* record) {
    int i = 0;
    while (i < 3 && record->rivals[i] == -1) {
      i++;
    }
    return i;
  };
  if (first_rival(item) < 3) {
    ShowNode(g, movie, -1, 13);
    if (race_kind == 3) {
      // Each rival's first rival, from the opponent's own item on.
      ItemRecord* link = At<ItemRecord>(frame.Local(3136));
      g.Call(sub_8258CB90, frame.Local(3136), frame.Local(128), 3004u);  // memcpy
      followed_chain = true;
      uint32_t child = 5;
      for (int i = first_rival(link); i < 3; i = first_rival(link)) {
        const int16_t rival = link->rivals[i];
        *chain++ = rival;
        ShowNode(g, movie, 13, child);
        SetText(g, movie, 13, child, uint64_t(int64_t(rival) + 4651));
        g.Call(sub_8258CB90, frame.Local(3136), guest::AddressOf(DataItem(rival)), 3004u);  // memcpy
        child++;
      }
    }
    for (uint32_t i = 0; i < 3; i++) {
      const int16_t rival = At<ItemRecord>(frame.Local(128))->rivals[i];
      if (rival != -1) {
        ShowNode(g, movie, 13, 5 + i);
        SetText(g, movie, 13, 5 + i, uint64_t(int64_t(rival) + 4651));
      }
    }
  }

  const uint32_t mark = ResultMark(ItemResultOf(save, id));
  g.Call(sub_8211A8D8, movie, 12, 17, mark);  // UiMovie::SetNodeTexture
  if (followed_chain && mark == 2) {
    const i32_be* rivals = At<i32_be>(frame.Local(96));
    for (int i = 0; i < 5 && rivals[i] != -1; i++) {
      if (ItemResultOf(save, rivals[i])->wins == 0) {
        g.Call(sub_8211A8D8, movie, 12, 17, 1u);  // UiMovie::SetNodeTexture
        break;
      }
    }
  }

  MovieGroup* pictures = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, -1, 12));
  MovieNode* category_picture = Child(pictures, 14);
  MovieNode* special_picture = Child(pictures, 15);
  if (category != 48 && category != 49) {
    ShowNode(g, movie, 12, 14);
    HideNode(g, movie, 12, 15);
    PictureOf(Child(reinterpret_cast<MovieGroup*>(category_picture), 0))->texture_entry = uint32_t(int32_t(category));
  } else {
    HideNode(g, movie, 12, 14);
    ShowNode(g, movie, 12, 15);
    PictureOf(Child(reinterpret_cast<MovieGroup*>(special_picture), 0))->texture_entry = uint32_t(id - 310);
  }
}

// LocationScreen::Transition11 (sub_8222BE40): to the next or previous
// opponent: the shown opponent (+800) stepped by the opponent menu's side
// and kept within the +808 opponents; the camera blend set
// (CameraAnims::SetGlobals: the location's blend animation from the old
// opponent's time to the new one's, over 30); the arrows, the opponent's
// info and specs shown;
// every opponent's named animation (84 + it) finished and the new one's
// played and looped. Every call: the movie run and the camera set from the
// blend's frame (on the original's frame, +128); once the blend is done,
// from the blend animation at the new opponent's time.
bool Transition11(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 240);
  UiMovie* movie = MenusMovie();
  AnimView* pose = StartPose(frame);
  if (*started == 0) {
    LocationScreen* screen = Screen();
    const int32_t stepped = int32_t(screen->opponent) + Cursor(kLocationMenu3)->side;
    int32_t shown = 0;
    if (stepped >= 0) {
      const int32_t last = int32_t(screen->opponent_count) - 1;
      shown = stepped > last ? last : stepped;
    }
    screen->opponent = uint32_t(shown);
    const int32_t opponent = int32_t(Screen()->opponent);
    const uint32_t from = *Element<u32_be>(kAnimationTimes, uint32_t(opponent - Cursor(kLocationMenu3)->side));
    const uint32_t to = *Element<u32_be>(kAnimationTimes, uint32_t(opponent));
    g.ctx.f1.f64 = double(*At<f32_be>(kBlendPasses));
    g.Call(sub_8214E6B0, from, to, uint32_t(Element<LocationAnimation>(kLocationAnimations, Screen()->location)->blend));  // CameraAnims::SetGlobals
    ShowArrows(g);
    ShowOpponentInfo(g);
    ShowOpponentSpecs(g);
    for (uint32_t i = 0; i < Screen()->opponent_count; i++) {
      FinishNamed(g, movie, int32_t(i + 84));
    }
    PlayNamed(g, movie, int32_t(Screen()->opponent + 84));
    LoopLastStarted(g, movie);
    *started = 1;
  }
  RunMovie(g, movie);
  const bool done = g.Call(sub_8214F200, pose) != 0;  // CameraAnims::Blend
  SetViewPose(pose);
  if (done) {
    const uint32_t time = *Element<u32_be>(kAnimationTimes, Screen()->opponent);
    g.Call(sub_8214EFE0, pose, uint32_t(Element<LocationAnimation>(kLocationAnimations, Screen()->location)->blend), time);  // CameraAnims::Evaluate
    SetViewPose(pose);
  }
  return done;
}

// LocationScreen::Transition9 (sub_8222B9B8): to the opponents' page: the
// movie reset; the pictures hidden when +888 is set, else the opponent
// menu's cursor back to row 0 (its previous row the old one); the menu
// highlights (named 13 to 22) and every opponent's (84 + it) finished, the
// arrows (17, 18) hidden, animation 2 played, the shown opponent's
// animation played and looped, its info shown, the camera at the blend animation's time for it, its specs
// and the opponents' pictures shown. Once
// the movie is done: the arrows set, animation 13 played and looped, the
// opponent menu's cursor reset over rows 0 to 6 (no wrap) and the card's
// color set.
bool Transition9(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 240);
  UiMovie* movie = MenusMovie();
  if (*started == 0) {
    ResetMovie(g);
    if (Screen()->unknown_888 != 0) {
      HidePictures(g);
    } else {
      MenuCursor* cursor = Cursor(kLocationMenu3);
      const int32_t row = cursor->row;
      cursor->row = 0;
      cursor->previous_row = row;
    }
    for (int32_t i = 0; i < 10; i++) {
      FinishNamed(g, movie, 13 + i);
    }
    for (uint32_t i = 0; i < Screen()->opponent_count; i++) {
      FinishNamed(g, movie, int32_t(i + 84));
    }
    HideNode(g, movie, -1, 18);
    HideNode(g, movie, -1, 17);
    PlayMovie(g, movie, 2);
    PlayNamed(g, movie, int32_t(Screen()->opponent + 84));
    LoopLastStarted(g, movie);
    ShowOpponentInfo(g);
    AnimView* pose = StartPose(frame);
    const uint32_t time = *Element<u32_be>(kAnimationTimes, Screen()->opponent);
    g.Call(sub_8214EFE0, pose, uint32_t(Element<LocationAnimation>(kLocationAnimations, Screen()->location)->blend), time);  // CameraAnims::Evaluate
    SetViewPose(pose);
    ShowOpponentSpecs(g);
    ShowOpponentPictures(g);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    ShowArrows(g);
    PlayMovie(g, movie, 13);
    LoopLastStarted(g, movie);
    ResetCursor(Cursor(kLocationMenu3), 6, false);
    SetCarColor(g);
  }
  return done;
}


// ---- Pack TP5: the opponent's texts, card and info, the screen's set-up

// A won opponent's rivals followed as Transition12 does (its item already at
// `copy`, each listed rival's copied over it): false at a rival not yet won.
// Unlike RivalsWon the wins are read once more when no rival is listed: the
// last rival's, or with none listed at all the word before the first result
// (item_results[-1]), as the game reads it.
bool RivalsWonFromInfoPage(Guest& g, const SaveData* save, uint32_t copy) {
  const ItemRecord* chain = At<ItemRecord>(copy);
  int32_t rival = -1;
  for (;;) {
    int listed = 0;
    while (listed < 3 && uint16_t(chain->rivals[listed]) == 0xFFFF) {
      listed++;
    }
    if (listed < 3) {
      rival = chain->rivals[listed];
      g.Call(sub_8258CB90, copy, DataItem(rival), 3004u);  // memcpy
    }
    const ItemResult* result =
        Element<ItemResult>(guest::AddressOf(save->item_results), uint32_t(rival));
    if (result->wins == 0) {
      return false;
    }
    if (listed == 3) {
      return true;
    }
  }
}

// LocationScreen::Transition12 (sub_82229380): to the opponent's texts (the
// info page). Its item is copied onto the original's 6,192-byte frame at
// +96. Once: every opponent's animation (84 + it) and the highlight (13)
// finished, the arrows (17, 18) hidden, animation 9 played; the text list
// picked as NextOpponentText picks it (with its own walk down the rivals, at
// +3104); the list's entry at +872 set as the text (5, 1: string 6,093 + its
// number), the more sign (5, 0) hidden, the entry's pictures shown and the
// screen's pictures hidden. Once the movie is done the more sign follows
// whether a page is still to come and the opponent menu's up and down lock.
bool Transition12(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 6192);
  UiMovie* movie = MenusMovie();
  const int16_t id = CopyOpponentItem(g, frame);
  const SaveData* save = SaveDataOf(0);
  if (*started == 0) {
    for (uint32_t i = 0; i < Screen()->opponent_count; i++) {
      FinishNamed(g, movie, int32_t(i + 84));
    }
    g.Call(sub_8211DFF8, movie, -1, 13);  // UiMovie::Finish
    HideNode(g, movie, -1, 17);
    HideNode(g, movie, -1, 18);
    PlayMovie(g, movie, 9);
    int standing = 0;
    uint32_t kind = 9;
    if (race_event::ItemAvailable(g, uint32_t(int32_t(id))) != 0) {
      standing = OpponentStanding(save, id);
      kind = 6 + uint32_t(standing);
    }
    const ItemRecord* item = At<ItemRecord>(frame.Local(96));
    if (uint16_t(item->race_kind) == 3 && standing == 2) {
      g.Call(sub_8258CB90, frame.Local(3104), frame.Local(96), 3004u);  // memcpy
      if (!RivalsWonFromInfoPage(g, save, frame.Local(3104))) {
        kind = 7;
      }
    }
    const uint32_t first = g.Call(sub_82117318, uint64_t(int64_t(id)), kind);  // DataTables::Find20
    const DataEntry20* entry = At<DataEntry20>(
        g.Call(sub_82117378, uint32_t(Screen()->unlock_entry) + first));  // DataTables::Entry20
    SetText(g, movie, 5, 1, uint32_t(Screen()->unlock_entry) + first + 6093);
    HideNode(g, movie, 5, 0);
    ShowPicturePair(g, movie, entry->unknown_12[1]);
    HidePictures(g);
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    if (g.Call(sub_8211DA98, movie, 5, 1) != 0) {  // UiMovie::HasMoreText
      ShowNode(g, movie, 5, 0);
    } else {
      HideNode(g, movie, 5, 0);
    }
    Cursor(kLocationMenu3)->up_down_locked = 1;
  }
  return done;
}

// The camera's eye kept for others each update ([0x8264EA40]).
constexpr uint32_t kViewEye = 0x8264EA40;

// LocationScreen::UpdatePage (sub_8222C6E0): the page shown runs (page 10
// does nothing; -1 none), the camera's eye is kept at [0x8264EA40], and
// after a resume (+900) the screen goes back to page 0 at once.
void UpdatePage(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 240);
  switch (Pages()->page) {
    case 0: Page0(g, dispatcher); break;
    case 1: Page1(g); break;
    case 2: Page2(g); break;
    case 3: Page3(g); break;
    case 4: Page4(g); break;
    case 5: Page5(g); break;
    case 6: Page6(g, dispatcher); break;
    case 7: Page7(dispatcher); break;
    case 8: Page8(g, machine); break;
    case 9: Page9(g, machine); break;
    case 11: Page11(g, machine); break;
    case 12: Page12(g); break;
    case 13: Page13(g); break;
    case 14: Page14(g); break;
    case 15: Page15(g); break;
    default: break;  // Page 10 (an empty function) and -1.
  }
  LocationScreen* screen = Screen();
  *At<Vector>(kViewEye) = screen->view.eye;
  if (screen->resumed != 0) {
    screen->resumed = 0;
    ShowPage(Pages(), 0);
  }
}

// LocationScreen::Start (sub_8222CB58): the card lit (+892) when the
// selected garage car's spec has its byte +771 set to 1; the movie reset.
// After a race (the stages' word +808 set, a last entry, +816 clear) the
// result texts start from the first (+872/+876 cleared): transition 23 to
// page 12; else with unlocks to show transition 25 to page 13, or
// transition 0 to page 0. Then a 30-pass fade in.
void Start(Guest& g) {
  StackFrame frame(g.ctx, 128);
  const SaveData* save = SaveDataOf(0);
  const Car* car = reinterpret_cast<const Car*>(save->garage.Selected().car);
  const CarSpec* spec = CarSpecOf(car->car_id);
  Screen()->light_card = spec->block2.uses_car0_parts == 1 ? 1 : 0;
  ResetMovie(g);
  const SaveData* after = SaveDataOf(0);
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  const RaceEntry* last = RaceEntriesAt(&race->entries, -1);
  const bool raced = g.Call(sub_820FFDB8, &race->stages) != 0;  // Stages::Word808
  if (raced && last != nullptr && Screen()->leaving == 0) {
    Screen()->unlock_entry = 0;
    Screen()->unlock_table = 0;
    StartTransition(Pages(), 23, kNoPage, 12);
  } else if (after->unknown_117168 == 0) {
    StartTransition(Pages(), 0, kNoPage, 0);
  } else {
    StartTransition(Pages(), 25, kNoPage, 13);
  }
  ScreenFadesFadeIn(30, 0, 0, 0, 0);
}

CarScene* TheCarScene() { return At<CarScene>(*At<u32_be>(kScene)); }

// The screen's transitions by number (the original's table on Update's
// frame). True once done.
bool RunTransition(Guest& g, int32_t transition, u32_be* started) {
  switch (transition) {
    case 0: return Transition0(g, started);
    case 1: return Transition1(g, started);
    case 2: return Transition2(g, started);
    case 3: return Transition3(g, started);
    case 4: return Transition4(g, started);
    case 5: return Transition5(g, started);
    case 6: return Transition6(g, started);
    case 7: return Transition7(g, started);
    case 8: return Transition8(g, started);
    case 9: return Transition9(g, started);
    case 10: return Transition10(g, started);
    case 11: return Transition11(g, started);
    case 12: return Transition12(g, started);
    case 13:
    case 15: return Transition13(g, started);
    case 14: return Transition14(g, started);
    case 16: return Transition16(g, started);
    case 17: return Transition17(g, started);
    case 18: return Transition18(g, started);
    case 19:
    case 20: return RunMenus(g, started, true);
    case 21:
    case 22: return true;  // sub_82432A68: a debug switch, always on.
    case 23: return OpponentResultTexts(g, started, true);
    case 24:
    case 26: return Transition24(g, started);
    case 25: return Transition25(g, started);
    case 27: return Transition27(g, started);
    case 28: return Transition28(g, started);
    case 29: return Transition29(g, started);
    case 30: return Transition30(g, started);
    case 31: return CloseCard(g, started, true);
    case 32: return Transition32(g, started);
    case 33: return OpponentResultTexts(g, started, false);
    case 34: return CloseCard(g, started, false);
    case 35: return RunMenus(g, started, false);
    default: return true;  // The table has 36; none past it is started.
  }
}

// LocationScreen::Update (sub_8222C840): the transition running, or else the
// menus' movie run; then the parking area drawn (CourseView::Draw), the car
// scene's word +5004 set, the camera updated, and the cars updated and drawn.
void Update(Guest& g) {
  StackFrame frame(g.ctx, 432);
  const bool stepped = RunPagesStep(kLocationPages, [&](int32_t transition, u32_be* started) {
    return RunTransition(g, transition, started);
  });
  if (!stepped) {
    RunMovie(g, MenusMovie());
  }
  g.Call(sub_82225DE0, Screen());  // CourseView::Draw (wrapped)
  CarScene* scene = TheCarScene();
  scene->unknown_5004 = 1;
  UpdateView(g);
  g.Call(sub_820C93A8);             // CarScene::Update (wrapped)
  g.Call(sub_820C5BA0, scene, 0u);  // CarScene::DrawObjects (wrapped)
}

// Matrix::Multiply (sub_8209BE70): out = a x b (out may be either).
void MultiplyMatrices(Guest& g, uint32_t out, uint32_t a, uint32_t b) {
  g.Call(sub_8209BE70, out, a, b);
}

// Scalar float math runs with denormals kept (the vector code the matrix
// calls run turns flushing on), as the original switches.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// Matrix::RotateX, RotateY and RotateZ (sub_820A6818, sub_820A68E8,
// sub_820A3088): `matrix` made a rotation by `angle` radians.
void RotateX(Guest& g, uint32_t matrix, float angle) {
  ScalarFloats(g);
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A6818, matrix);
}
void RotateY(Guest& g, uint32_t matrix, float angle) {
  ScalarFloats(g);
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A68E8, matrix);
}
void RotateZ(Guest& g, uint32_t matrix, float angle) {
  ScalarFloats(g);
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A3088, matrix);
}

constexpr float kDegreesToRadians = 0.017453292f;  // .rdata 0x82002920

// An identity matrix written at `at` (a frame's scratch, as the original
// builds them before copying).
uint32_t WriteIdentity(uint32_t at) {
  Matrix* m = At<Matrix>(at);
  m->right = {1.0f, 0.0f, 0.0f, 0.0f};
  m->up = {0.0f, 1.0f, 0.0f, 0.0f};
  m->forward = {0.0f, 0.0f, 1.0f, 0.0f};
  m->position = {0.0f, 0.0f, 0.0f, 1.0f};
  return at;
}

// LocationScreen::PoseCar (sub_82226080): poses an opponent's parked car
// model from its car's data. The opponent's item (RaceEvent::GroupItem of
// `opponent`, written at +144 of the 9,424-byte frame) is copied to +6240;
// a car built from its build at +2336 (Car::Init, Car::FromBuild, its word
// +3888 bit 0 set, Car::Refresh) and its car data at +480 (CarData::CarData,
// Vehicle::SetupFromCar). The body (the model's transform) is raised by the
// mean of the axles' radius less ride height and turned by zero angles; each
// wheel's spin matrix is reset and turned by its axle's camber and toe
// (negated on the right), and its mount reset and moved to (half the
// wheelbase, forward or back; the radius less the body's rise; the axle's
// half track, negated on the left). The model's +5020 is set first.
void PoseCar(Guest& g, SceneModel* model, uint32_t opponent) {
  StackFrame frame(g.ctx, 9424);
  CopyGroupItem(g, frame, opponent, 6240, 144);
  const ItemRecord* item = At<ItemRecord>(frame.Local(6240));
  Car* car = At<Car>(frame.Local(2336));
  CarData* data = At<CarData>(frame.Local(480));
  model->unknown_5020 = 1;
  race_setup::InitCar(g, car);
  race_setup::FromBuild(g, car, &item->build);
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  CarDataConstruct(g, data);
  SetUpCarData(g, data, car);

  ScalarFloats(g);
  const CarAxle& front = data->axles[0];
  const CarAxle& rear = data->axles[1];
  const float front_rise = front.radius - data->front_height;
  const float rear_rise = rear.radius - data->rear_height;
  // The game takes sin of both axles' camber in degrees and drops the answers.
  g.ctx.f1.f64 = double(front.camber_angle * kDegreesToRadians);
  g.Call(sub_8258E140);  // sin
  ScalarFloats(g);
  g.ctx.f1.f64 = double(rear.camber_angle * kDegreesToRadians);
  g.Call(sub_8258E140);  // sin
  ScalarFloats(g);
  const float rise = (rear_rise + front_rise) * 0.5f;

  // The body: raised, then turned by zero about z and y.
  const uint32_t body = guest::AddressOf(&model->transform);
  const uint32_t lift = frame.Local(160);
  *At<Matrix>(lift) = *At<Matrix>(WriteIdentity(frame.Local(80)));
  At<Matrix>(lift)->position.x = 0.0f;
  At<Matrix>(lift)->position.y = rise;
  At<Matrix>(lift)->position.z = 0.0f;
  MultiplyMatrices(g, body, lift, body);
  const uint32_t turn = frame.Local(416);
  *At<Matrix>(turn) = *At<Matrix>(WriteIdentity(frame.Local(80)));
  RotateZ(g, lift, 0.0f);
  MultiplyMatrices(g, turn, turn, lift);
  RotateY(g, lift, 0.0f);
  MultiplyMatrices(g, turn, turn, lift);
  MultiplyMatrices(g, body, turn, body);
  const uint32_t rotation = frame.Local(224);
  game::MatrixInverse(g, At<Matrix>(rotation), At<Matrix>(body));  // Matrix::Inverse

  // The wheels: front left, front right, rear left, rear right.
  const float half_wheelbase = data->wheelbase * 0.5f;
  for (uint32_t axle = 0; axle < 2; axle++) {
    for (uint32_t side = 0; side < 2; side++) {
      const uint32_t wheel = axle * 2 + side;
      const uint32_t spin = guest::AddressOf(&model->wheel_spins[wheel]);
      const uint32_t mount = guest::AddressOf(&model->wheel_mounts[wheel]);
      g.Call(sub_8258CB90, spin, WriteIdentity(frame.Local(80)), 64u);    // memcpy (wrapped)
      g.Call(sub_8258CB90, mount, WriteIdentity(frame.Local(288)), 64u);  // memcpy (wrapped)
      const CarAxle& on = axle == 0 ? front : rear;
      const float camber = side == 0 ? float(on.camber_angle) : -float(on.camber_angle);
      const float toe = side == 0 ? float(on.toe) : -float(on.toe);
      RotateX(g, rotation, camber);
      MultiplyMatrices(g, spin, spin, rotation);
      RotateY(g, rotation, toe);
      MultiplyMatrices(g, spin, spin, rotation);

      // The game takes the front radius on the left and the rear's on the right.
      ScalarFloats(g);
      const float half_track = on.position.z;
      const uint32_t place = frame.Local(352);
      *At<Matrix>(place) = *At<Matrix>(WriteIdentity(frame.Local(160)));
      At<Matrix>(place)->position.x = axle == 0 ? half_wheelbase : -half_wheelbase;
      At<Matrix>(place)->position.y = (side == 0 ? front.radius : rear.radius) - rise;
      At<Matrix>(place)->position.z = side == 0 ? -half_track : half_track;
      RotateZ(g, rotation, -0.0f);
      MultiplyMatrices(g, place, place, rotation);
      MultiplyMatrices(g, mount, mount, place);
    }
  }
  for (uint32_t wheel = 0; wheel < 4; wheel++) {
    const uint32_t mount = guest::AddressOf(&model->wheel_mounts[wheel]);
    RotateZ(g, rotation, -0.0f);
    MultiplyMatrices(g, mount, mount, rotation);
  }
}

// LocationScreen::PollLoad (sub_82226D18): once the location's camera
// animations are in, the camera is posed from its view animation's frame 0;
// the car scene is updated and drawn; each opponent's parked car is placed
// by the object animation at its time, posed (PoseCar) and polled. Once
// every car, the set a pictures, the two movies and the scenery are loaded,
// the screen fades in (once), the menus movie's two pictures (scene 6,
// children 1 and 0) are kept at +544, and the machine goes to Start with its
// movie loaded. The 336-byte frame is the original's, its records at their
// offsets: Vehicle::SetupFromCar under PoseCar can read past the car into it.
void PollLoad(Guest& g, FrontEndScreen* machine) {
  StackFrame frame(g.ctx, 336);
  auto animation = [] {
    return Element<LocationAnimation>(kLocationAnimations, Screen()->location);
  };
  if (g.Call(sub_8214E970, animation()->view) == 0) {  // CameraAnims::Find
    return;
  }
  // The pose's two points are built at +112 and +96 first, then copied in.
  const Vector point = {0.0f, 0.0f, 0.0f, 1.0f};
  *At<Vector>(frame.Local(112)) = point;
  *At<Vector>(frame.Local(96)) = point;
  AnimView* pose = StartPose(frame);
  g.Call(sub_8214EFE0, pose, animation()->view, 0u);  // CameraAnims::Evaluate
  SetViewPose(pose);

  CarScene* scene = TheCarScene();
  g.Call(sub_820C93A8);             // CarScene::Update (wrapped)
  g.Call(sub_820C5BA0, scene, 0u);  // CarScene::DrawObjects (wrapped)
  for (uint32_t i = 0; i < Screen()->opponent_count; i++) {
    // The opponent's parked car. The original places a missing one (0) at
    // address 0's offsets before PoseCar stops on it.
    const uint32_t car =
        guest::AddressOf(CarScenePoolObject(scene, 7, int32_t(Screen()->models[i])));
    SceneModel* model = At<SceneModel>(car);
    if (g.Call(sub_8214E970, animation()->object) == 0) {  // CameraAnims::Find
      return;
    }
    const uint32_t placement =
        guest::AddressOf(&reinterpret_cast<SceneModel*>(guest::Host(car))->transform);
    g.Call(sub_8258CB90, placement, WriteIdentity(frame.Local(176)), 64u);  // memcpy (wrapped)
    const uint32_t time = *Element<u32_be>(kAnimationTimes, i);
    g.Call(sub_8214F090, placement, animation()->object, time);  // CameraAnims::ObjectMatrix
    PoseCar(g, model, i);
    if (SceneModelPollLoad(g, model) == 0) {
      return;
    }
  }

  LocationScreen* screen = Screen();
  const uint32_t picture_count = screen->pictures_a.count;
  for (uint32_t i = 0; i < picture_count; i++) {
    if (At<LocationPicture>(screen->pictures_a.pictures[i])->loaded == 0) {
      return;
    }
  }
  const bool movies_loaded = MovieLoaded(kMenusMovie) && MovieLoaded(kCardMovie);
  if (!SceneryIsLoaded(g, At<SceneryManager>(Screen()->scenery)) || !movies_loaded) {
    return;
  }
  if (Screen()->fade_started == 0) {
    ScreenFadesFadeIn(30, 0, 0, 0, 0);
    Screen()->fade_started = 1;
  }
  // UiMovie::GetPictureTexture
  Screen()->unknown_544[0] = g.Call(sub_8211ACF8, MenusMovie(), 6, 1);
  Screen()->unknown_544[1] = g.Call(sub_8211ACF8, MenusMovie(), 6, 0);
  machine->movie_loaded = 1;
  machine->machine.state = 4;  // Start
}


// ---- Setting up and loading the screen

// The picture files: a picture id's file in set a and in set b.
constexpr uint32_t kPictureFilesA = 22695;
constexpr uint32_t kPictureFilesB = 22740;
// UiMovies::Open's files for movies 21 and 30.
constexpr uint32_t kMenusMovieFile = 22562;
constexpr uint32_t kCardMovieFile = 22572;
constexpr uint32_t kFadeInPasses = 0x82001BE4;  // Read-only word.
// Each course's scenery: pool 0's asset and the course record (8 bytes by
// course index; writable data).
constexpr uint32_t kCourseScenery = 0x825F2E40;

// A picture id added at the end of a set's load queue.
void QueuePicture(LocationPictureQueue* queue, uint32_t id) {
  queue->count = queue->count + 1;
  queue->ids[(queue->start + queue->count - 1) % 32] = id;
}

// A picture queued and its two files loaded: set a's, then set b's.
void LoadPicturePair(Guest& g, const u32_be& picture) {
  QueuePicture(&Screen()->queue_a, picture);
  LoadPicture(g, guest::AddressOf(Screen()), picture + kPictureFilesA, 0);
  QueuePicture(&Screen()->queue_b, picture);
  LoadPicture(g, guest::AddressOf(Screen()), picture + kPictureFilesB, 1);
}

// The pictures of an Entry56 list (DataTables::Entry56, sub_821172F8) from
// `index` on, each entry's step (+8) to the next until a step of 0; an
// entry's picture (+16) of -1 is skipped.
void LoadEntry56Pictures(Guest& g, uint32_t table, uint32_t index) {
  for (;;) {
    const DataEntry56* entry = At<DataEntry56>(g.Call(sub_821172F8, table, index));
    if (int32_t(uint32_t(entry->unknown_4[3])) != -1) {
      LoadPicturePair(g, entry->unknown_4[3]);
    }
    const uint32_t step = entry->unknown_4[1];
    if (step == 0) {
      return;
    }
    index += step;
  }
}

// An opponent's pictures: its 13 text lists (DataTables::Find20 and
// Entry20, sub_82117318 and sub_82117378), each entry's picture (+16) that
// isn't queued yet. A list whose first picture is -1 is skipped; later ones
// of -1 are loaded as the game does.
void LoadOpponentPictures(Guest& g, int32_t id) {
  for (uint32_t kind = 0; kind < 13; kind++) {
    uint32_t index = g.Call(sub_82117318, id, kind);
    const DataEntry20* entry = At<DataEntry20>(g.Call(sub_82117378, index));
    if (int32_t(uint32_t(entry->unknown_12[1])) == -1) {
      continue;
    }
    for (;;) {
      if (!IsPictureQueued(entry->unknown_12[1])) {
        LoadPicturePair(g, entry->unknown_12[1]);
      }
      const uint32_t step = entry->unknown_4;
      if (step == 0) {
        break;
      }
      index += step;
      entry = At<DataEntry20>(g.Call(sub_82117378, index));
    }
  }
}

// The pictures of the last race's result texts (the list NextResultText
// shows: 12 after a loss, else 10 when the counted opponent was won once,
// 11 after), stepping the screen's +872 through the list; +876 and +872
// cleared after. The first entry's item is copied onto the frame (+4176)
// to read its race kind.
void LoadResultPictures(Guest& g, StackFrame& frame, const SaveData* save) {
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  const RaceEntry* last = RaceEntriesAt(&race->entries, -1);
  if (last != nullptr) {
    const uint32_t opponent = OpponentOf(RaceEntriesAt(&race->entries, 0));
    g.Call(sub_8258CB90, frame.Local(4176), DataItem(int32_t(opponent)), 3004u);  // memcpy
    const ItemRecord* item = At<ItemRecord>(frame.Local(4176));
    const uint32_t counted = uint16_t(item->race_kind) == 3 ? OpponentOf(last) : opponent;
    uint32_t kind = 12;
    if (WonRace(last)) {
      kind = save->item_results[int32_t(counted)].wins == 1 ? 10 : 11;
    }
    for (;;) {
      const uint32_t first = g.Call(sub_82117318, opponent, kind);  // DataTables::Find20
      const DataEntry20* entry =
          At<DataEntry20>(g.Call(sub_82117378, Screen()->unlock_entry + first));  // DataTables::Entry20
      const uint32_t picture = entry->unknown_12[1];
      if (!IsPictureQueued(picture) && int32_t(picture) != -1) {
        LoadPicturePair(g, entry->unknown_12[1]);
      }
      const int32_t step = int32_t(uint32_t(entry->unknown_4));
      if (step == 0) {
        break;
      }
      Screen()->unlock_entry = Screen()->unlock_entry + step;
    }
  }
  Screen()->unlock_table = 0;
  Screen()->unlock_entry = 0;
}

// Each opponent's car parked: its item copied onto the frame (+4176), a
// model record (+7184, SceneModelRecord::SceneModelRecord and Reset) made
// from a car (+272: Car::Init, Car::FromBuild, its word +3888 bit 1 set,
// Car::Refresh); a model of the car scene's pool 7 claimed (kept in
// +824 on), set up from the record and its +4296 set.
void ParkOpponentCars(Guest& g, StackFrame& frame, CarScene* scene) {
  for (uint32_t opponent = 0; opponent < Screen()->opponent_count; opponent++) {
    CopyGroupItem(g, frame, opponent, 4176);
    const ItemRecord* item = At<ItemRecord>(frame.Local(4176));
    SceneModelRecord* record = At<SceneModelRecord>(frame.Local(7184));
    Car* car = At<Car>(frame.Local(272));
    SceneModelRecordInit(*record);
    SceneModelRecordReset(*record);
    race_setup::InitCar(g, car);
    race_setup::FromBuild(g, car, &item->build);
    car->unknown_3888 = car->unknown_3888 | 2;
    RefreshCar(g, *car);
    g.Call(sub_82159880, record, car, int32_t(int16_t(uint16_t(car->unknown_0))));  // SceneModelRecord::FromCar
    u32_be* model_index = At<u32_be>(guest::AddressOf(Screen()->models) + 4 * opponent);
    *model_index = uint32_t(CarScenePoolClaim(scene, CarScene::kModelPool));
    model_index = At<u32_be>(guest::AddressOf(Screen()->models) + 4 * opponent);
    const uint32_t model = ScenePoolsSetUpB(g, scene, CarScene::kModelPool, *model_index,
                                            guest::AddressOf(record));
    At<SceneModel>(model)->unknown_4296 = 1;
  }
}

// LocationScreen::SceneryIndex (sub_8228C488): the course index of a
// location's scenery row in a mode.
uint32_t SceneryIndex(uint32_t row, uint32_t mode) { return (row + 2) * 3 + mode; }

// The parking area's scenery set up (Scenery::Setup) from the location's
// scenery row and the save's mode (SceneryIndex): a configuration of mode
// 0, one view, built on the frame (+96) with its +32 left as the stack
// holds it, then started loading.
void LoadScenery(Guest& g, StackFrame& frame) {
  const SaveData* save = SaveDataOf(0);
  const uint32_t row = Element<LocationAnimation>(kLocationAnimations, Screen()->location)->scenery_row;
  const uint32_t course = SceneryIndex(row, save->mode);
  SceneryConfiguration* config = At<SceneryConfiguration>(frame.Local(96));
  config->mode = 0;
  config->last_view = 0;
  std::memset(config->unknown_8, 0, sizeof(config->unknown_8));
  const u32_be* entry = Element<u32_be>(kCourseScenery, 2 * course);
  config->pool0_asset.address = entry[0];
  config->course.address = entry[1];
  config->has_pool0 = 0;
  config->has_pool1 = 0;
  ScenerySetup(g, At<SceneryManager>(Screen()->scenery), guest::AddressOf(config));
  SceneryStartLoad(g, At<SceneryManager>(Screen()->scenery));
}

// LocationScreen::SetUp (sub_82229DD8; state 1): the location's three
// camera animations loaded (CameraAnims::Load); the pictures loaded: the
// save's unlocks' lists, the location list's entries (the save's list
// copied onto the 11,536-byte frame at +160), each opponent's text lists
// and the last race's result texts; the car scene's +5004 set; the
// opponents' cars parked; the scenery loaded; movies 21 and 30 opened; a
// fade in started and +896 cleared.
void SetUp(Guest& g) {
  StackFrame frame(g.ctx, 11536);
  SaveData* save = SaveDataOf(0);
  const uint32_t animations = kLocationAnimations;
  g.Call(sub_8214F190, Element<LocationAnimation>(animations, Screen()->location)->view);    // CameraAnims::Load
  g.Call(sub_8214F190, Element<LocationAnimation>(animations, Screen()->location)->blend);   // CameraAnims::Load
  g.Call(sub_8214F190, Element<LocationAnimation>(animations, Screen()->location)->object);  // CameraAnims::Load

  for (uint32_t i = 0; i < save->unknown_117168; i++) {
    const SaveUnlock& unlock = save->unlocks[i];
    *At<u32_be>(frame.Local(144)) = unlock.shown;
    LoadEntry56Pictures(g, unlock.table, uint32_t(int32_t(unlock.entry)));
  }

  g.Call(sub_8258CB90, frame.Local(160), &save->locations[Screen()->location], 100u);  // memcpy
  const SaveLocationRecord* list = At<SaveLocationRecord>(frame.Local(160));
  const uint32_t rows = list->count;
  for (uint32_t row = 0; row < rows; row++) {
    const SaveLocationEntry& listed = list->entries[row];
    const DataEntry56* entry =
        At<DataEntry56>(g.Call(sub_821172F8, listed.table, listed.entry));  // DataTables::Entry56
    if (int32_t(uint32_t(entry->unknown_4[3])) != -1) {
      LoadPicturePair(g, entry->unknown_4[3]);
    }
  }

  for (uint32_t opponent = 0; opponent < Screen()->opponent_count; opponent++) {
    LoadOpponentPictures(g, CopyGroupItem(g, frame, opponent, 4176));
  }
  LoadResultPictures(g, frame, save);

  CarScene* scene = TheCarScene();
  scene->unknown_5004 = 1;
  ParkOpponentCars(g, frame, scene);
  LoadScenery(g, frame);
  g.Call(sub_8211E9C8, kMenusMovie, kMenusMovieFile);  // UiMovies::Open
  g.Call(sub_8211E9C8, kCardMovie, kCardMovieFile);    // UiMovies::Open
  ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
  Screen()->fade_started = 0;
}

// LocationScreen::Reset (sub_822254A0)
void ResetScreen(Guest& g, LocationScreen* screen) {
  screen->unknown_0 = 0;
  screen->scenery = 0;
  screen->opponent = 0;
  screen->teardown_started = 0;
  screen->teardown_polls = 0;
  screen->unknown_864 = 14;
  ResetView(g, &screen->view);
  screen->pictures_a.count = 0;
  screen->pictures_b.count = 0;
  screen->unknown_544[0] = 0;
  screen->unknown_544[1] = 0;
  screen->opponent_count = 0;
  screen->group = 4;
  screen->location = 0;
  screen->unknown_868 = 0;
  screen->unlock_entry = 0;
  screen->unlock_table = 0;
  screen->list_count = 0;
  screen->next_page = -1;
  screen->next_transition = -1;
  screen->leaving = 0;
  screen->unknown_820 = 0;
  screen->unknown_888 = 0;
  screen->light_card = 0;
  screen->resumed = 0;
}

// A menu cursor over rows 0 to `last` (the pages are fresh, so the words not
// written read 0).
MenuCursor* NewCursor(Guest& g, uint32_t global, int32_t last, int32_t wraps) {
  MenuCursor* cursor = At<MenuCursor>(AllocPages(g, uint32_t(sizeof(MenuCursor))));
  *At<u32_be>(global) = guest::AddressOf(cursor);
  cursor->first_row = 0;
  cursor->last_row = last;
  cursor->wraps = wraps;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  cursor->wrapped = 0;
  return cursor;
}

// ParkingArea::SetUpScene (sub_82225548; the machine's Create, wrapped by
// hooks/parking_area_wheels.cpp): the screen's blocks (its pages, the screen
// reset, its four menus), the location from the save (14 to 19: locations 0
// to 5, groups 4 to 9) with its list's rows and its group's opponents, the
// scenery, the car scene (model set 1, seven of each model), the viewports
// and camera passes; then the machine's next state (1 when the movie opens at
// once, else 9). The scene's set-up record is on the original's 320-byte
// frame at +80 (its last word is never written).
void SetUpScene(Guest& g, FrontEndScreen* machine) {
  constexpr uint32_t kSceneryManager = 0x826B51FC;  // [it] the scenery (Scenery::Create)
  constexpr uint32_t kFirstLocation = 14;
  constexpr uint32_t kLocations = 6;
  constexpr uint32_t kFirstGroup = 4;
  constexpr uint32_t kParkedModelSet = 1;
  constexpr int32_t kParkedCars = 7;
  StackFrame frame(g.ctx, 320);
  machine->movie_loaded = 0;
  SaveData* save = SaveDataOf(0);

  ScreenPages* pages = At<ScreenPages>(AllocPages(g, uint32_t(sizeof(ScreenPages))));
  *At<u32_be>(kLocationPages) = guest::AddressOf(pages);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;
  *At<u32_be>(kLocationScreen) = AllocPages(g, uint32_t(sizeof(LocationScreen)));
  ResetScreen(g, Screen());
  Screen()->unknown_864 = save->unknown_6108;
  const uint32_t place = Screen()->unknown_864 - kFirstLocation;
  if (place < kLocations) {
    Screen()->location = place;
    Screen()->group = kFirstGroup + place;
  }
  LocationScreen* screen = Screen();
  const SaveLocationRecord* list =
      Element<SaveLocationRecord>(guest::AddressOf(save->locations), screen->location);
  g.Call(sub_8258CB90, frame.Local(128), list, 100u);  // memcpy
  screen->list_count = At<SaveLocationRecord>(frame.Local(128))->count;
  const RaceEvent* event = race_event::Current();
  const uint32_t group = Screen()->group;
  const uint32_t counted = group - kFirstGroup <= 5 ? group : kFirstGroup;
  Screen()->opponent_count = uint32_t(int32_t(int16_t(event->groups[counted].open)));

  MenuCursor* menu = NewCursor(g, kLocationMenu, 4, 1);
  if (Screen()->leaving == 1) {
    const int32_t row = menu->row;
    menu->row = 2;
    menu->previous_row = row;
  }
  NewCursor(g, kLocationMenu2, int32_t(Screen()->list_count) - 1, 1);
  NewCursor(g, kLocationMenu3, int32_t(Screen()->opponent_count) - 1, 0);
  NewCursor(g, kLocationMenu4, 2, 1);

  SceneryCreate(g);
  Screen()->scenery = *At<u32_be>(kSceneryManager);
  g.Call(sub_820C8808);  // CarScene::Create
  const uint32_t car_scene = *At<u32_be>(kScene);
  CarSceneRecord* record = At<CarSceneRecord>(frame.Local(80));
  record->model_set = kParkedModelSet;
  record->car_models = kParkedCars;
  record->car_parts = kParkedCars;
  record->interiors = kParkedCars;
  record->cockpits = 0;
  record->pool4_objects = kParkedCars;
  record->wheels = kParkedCars;
  record->unknown_28 = kParkedCars;
  record->traffic_cars = 0;
  record->load_buffer = 0;
  record->load_buffer_size = 0;
  g.Call(sub_820C8B88, car_scene, record, 1u);  // CarScene::SetUp
  ViewportsInit(g);
  g.Call(sub_820AA160);  // CameraPasses::EnableForView (wrapped)
  TheCameraAnimations()->count = 0;  // CameraAnims::Clear
  machine->machine.state = machine->open_at_start != 0 ? 1 : 9;
}

// The screen's machine: its states' handlers in InitStates' order, and
// where InitStates builds and copies each functor on its 1,360-byte frame.
constexpr uint32_t kInitFrame = 1360;
constexpr uint32_t kStateCreate = 0, kStateSetUp = 1, kStateLoad = 2, kStateStart = 4,
                   kStateRun = 5, kStateDestroy = 7, kStateClosing = 8, kStateWait = 9,
                   kState10 = 10;
constexpr Transition kLocationTransitions[] = {
    {kStateCreate, ScreenMessage::kDraw, 0x82225548, 0},             // Create (wrapped)
    {kStateSetUp, ScreenMessage::kDraw, 0x82229DD8, kStateLoad},      // SetUp
    {kStateLoad, ScreenMessage::kDraw, 0x82226D18, 0},               // PollLoad
    {kStateStart, ScreenMessage::kDraw, 0x8222CB58, kStateRun},       // Start
    {kStateRun, ScreenMessage::kDraw, 0x8222C6E0, 0},                // UpdatePage
    {kStateRun, ScreenMessage::kTick, 0x8222C840, 0},                // Update
    {kStateRun, 5, 0x82226C88, 0},                                 // RunCardMovie
    {kStateRun, 14, 0x82224C50, 0},                                  // OnMessage14
    {kStateRun, 15, 0x82224CB0, 0},                                  // OnMessage15
    {kStateRun, 17, 0x82224CB0, 0},                                  // OnMessage15
    {kStateRun, 18, 0x8222A488, 0},                                  // ApplyQueuedPage
    {kStateRun, 20, 0x82224CD0, 0},                                  // OnMessage20
    {kStateRun, 6, 0x82227058, kStateClosing},                      // OnMessage6
    {kStateClosing, ScreenMessage::kWaitDone, 0x822270F0, 0},        // OnMessage3
    {kStateWait, 7, 0x821BA140, 0},                                  // ScreenMachine::Reenter
    {kStateRun, ScreenMessage::kClose, 0x82227158, 0},               // Unload
    {kStateWait, ScreenMessage::kClose, 0x82227158, 0},              // Unload
    {kState10, ScreenMessage::kClose, 0x82227158, 0},              // Unload
    {kStateDestroy, ScreenMessage::kClose, 0x82226040, 6},           // Destroy
};
constexpr FunctorSlots kLocationSlots[] = {
    {676, 708},  {644, 1252}, {196, 804},  {452, 1060}, {260, 868},  {580, 1188}, {324, 932},
    {516, 1124}, {388, 996},  {132, 740},  {164, 772},  {228, 836},  {292, 900},  {356, 964},
    {420, 1028}, {484, 1092}, {548, 1156}, {612, 1220}, {100, 1284}};

// LocationScreen::InitStates (sub_8222CD00): the machine's transitions,
// then its state to 0.
void InitStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kLocationTransitions, kLocationSlots, kInitFrame);
  machine->machine.state = kStateCreate;
}

}  // namespace
}  // namespace game

using guest::At;

#define SBX_LOCATION_FALLBACK(name) \
  REX_FUNC_PROLOGUE();              \
  if (!game::On()) {                \
    __imp__##name(ctx, base);       \
    return;                         \
  }                                 \
  guest::Guest g(ctx, base);        \
  (void)g;

// LocationScreen::Reset
extern "C" REX_FUNC(sub_822254A0) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_location_screen)) {
    __imp__sub_822254A0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  game::ResetScreen(g, At<game::LocationScreen>(ctx.r3.u32));
}

// ParkingArea::SetUpScene's original's work, for hooks/parking_area_wheels.cpp's
// wrapper: r3 the screen's machine.
void hooks::NativeLocationScreen_SetUpScene(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_location_screen)) {
    __imp__sub_82225548(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  game::SetUpScene(g, At<game::FrontEndScreen>(ctx.r3.u32));
}

// Messages: r3 the machine, r4 the dispatcher.
extern "C" REX_FUNC(sub_82224C50) {
  SBX_LOCATION_FALLBACK(sub_82224C50)
  game::OnMessage14();
}
extern "C" REX_FUNC(sub_82224CB0) {
  SBX_LOCATION_FALLBACK(sub_82224CB0)
  game::QueuePage(0);
}
extern "C" REX_FUNC(sub_82224CD0) {
  SBX_LOCATION_FALLBACK(sub_82224CD0)
  game::QueuePage(10);
}
extern "C" REX_FUNC(sub_822270F0) {
  SBX_LOCATION_FALLBACK(sub_822270F0)
  game::OnMessage3(At<game::FrontEndScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32));
}

// Pages: r3 the dispatcher, r4 the machine.
extern "C" REX_FUNC(sub_82227618) {
  SBX_LOCATION_FALLBACK(sub_82227618)
  game::Page7(At<game::MessageDispatcher>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82225B60) {
  SBX_LOCATION_FALLBACK(sub_82225B60)
  game::Page8(g, At<game::FrontEndScreen>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_82225BD0) {
  SBX_LOCATION_FALLBACK(sub_82225BD0)
  game::Page9(g, At<game::FrontEndScreen>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_8222A488) {
  SBX_LOCATION_FALLBACK(sub_8222A488)
  game::ApplyQueuedPage(g);
}

extern "C" REX_FUNC(sub_82225CD0) {
  SBX_LOCATION_FALLBACK(sub_82225CD0)
  ctx.r3.u64 = game::HasMoreUnlocks() ? 1 : 0;
}
extern "C" REX_FUNC(sub_82225110) {
  SBX_LOCATION_FALLBACK(sub_82225110)
  ctx.r3.u64 = game::NextUnlockEntry(g) ? 1 : 0;
}

// r3 the picture's id.
extern "C" REX_FUNC(sub_82226BE8) {
  SBX_LOCATION_FALLBACK(sub_82226BE8)
  game::LocationScreen* screen = game::TheLocationScreen();
  ctx.r3.u64 = game::FindPictureTexture(screen->pictures_a, screen->unknown_544[0], ctx.r3.u32);
}
extern "C" REX_FUNC(sub_82226C38) {
  SBX_LOCATION_FALLBACK(sub_82226C38)
  game::LocationScreen* screen = game::TheLocationScreen();
  ctx.r3.u64 = game::FindPictureTexture(screen->pictures_b, screen->unknown_544[1], ctx.r3.u32);
}
extern "C" REX_FUNC(sub_82226CC8) {
  SBX_LOCATION_FALLBACK(sub_82226CC8)
  ctx.r3.u64 = game::IsPictureQueued(ctx.r3.u32) ? 1 : 0;
}
// r3 the picture; the screen.
extern "C" REX_FUNC(sub_82225F30) {
  SBX_LOCATION_FALLBACK(sub_82225F30)
  game::FreePicture(g, At<game::LocationPicture>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82225F90) {
  SBX_LOCATION_FALLBACK(sub_82225F90)
  game::FreePictures(g, At<game::LocationScreen>(ctx.r3.u32));
}
// r3 the machine.
extern "C" REX_FUNC(sub_82226D18) {
  SBX_LOCATION_FALLBACK(sub_82226D18)
  game::PollLoad(g, At<game::FrontEndScreen>(ctx.r3.u32));
}
// r3 the machine.
extern "C" REX_FUNC(sub_82226040) {
  SBX_LOCATION_FALLBACK(sub_82226040)
  game::Destroy(g, At<game::FrontEndScreen>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82225D18) {
  SBX_LOCATION_FALLBACK(sub_82225D18)
  ctx.r3.u64 = game::FreeScreen(g) ? 1 : 0;
}
// r3 the answer, r4 the mode; answers r3.
extern "C" REX_FUNC(sub_8222D758) {
  SBX_LOCATION_FALLBACK(sub_8222D758)
  const uint32_t answer = ctx.r3.u32;
  game::ModeType5NextMode(g, At<game::NextMode>(answer), ctx.r4.u32);
  ctx.r3.u64 = answer;
}

extern "C" REX_FUNC(sub_82226C88) {
  SBX_LOCATION_FALLBACK(sub_82226C88)
  ctx.r3.u64 = game::RunCardMovie(g);
}
// r3 the row.
extern "C" REX_FUNC(sub_82229AC0) {
  SBX_LOCATION_FALLBACK(sub_82229AC0)
  game::SetRowY(9, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_82229B30) {
  SBX_LOCATION_FALLBACK(sub_82229B30)
  game::SetRowY(10, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_822286F8) {
  SBX_LOCATION_FALLBACK(sub_822286F8)
  game::SetCarColor(g);
}
// r3 the kind, r4 the base string.
extern "C" REX_FUNC(sub_82225188) {
  SBX_LOCATION_FALLBACK(sub_82225188)
  ctx.r3.u64 = game::KindText(ctx.r3.s32, ctx.r4.u32);
}
extern "C" REX_FUNC(sub_82229BA0) {
  SBX_LOCATION_FALLBACK(sub_82229BA0)
  game::ShowArrows(g);
}
// LocationScreen::SceneryConfig (sub_8228C488): (r3 + 2) x 3 + r4.
extern "C" REX_FUNC(sub_8228C488) {
  SBX_LOCATION_FALLBACK(sub_8228C488)
  ctx.r3.u64 = uint64_t((ctx.r3.u64 + 2) * 3 + ctx.r4.u64);
}

// Transitions: r3 the started word; answer done.
#define SBX_LOCATION_TRANSITION(name, call)                                  \
  extern "C" REX_FUNC(name) {                                                \
    SBX_LOCATION_FALLBACK(name)                                              \
    [[maybe_unused]] guest::u32_be* started = At<guest::u32_be>(ctx.r3.u32); \
    ctx.r3.u64 = (call) ? 1 : 0;                                             \
  }
SBX_LOCATION_TRANSITION(sub_82228830, game::Transition1(g, started))
SBX_LOCATION_TRANSITION(sub_82229938, game::Transition18(g, started))
SBX_LOCATION_TRANSITION(sub_822299F0, game::RunMenus(g, started, true))
SBX_LOCATION_TRANSITION(sub_82229A58, game::RunMenus(g, started, false))

// No arguments; r3 the last array (sign-extended), as the original leaves it.
extern "C" REX_FUNC(sub_82225918) {
  SBX_LOCATION_FALLBACK(sub_82225918)
  game::UpdateView(g);
  ctx.r3.s64 = int32_t(game::kLightsOne2);
}

// r3 the screen.
extern "C" REX_FUNC(sub_82225278) {
  SBX_LOCATION_FALLBACK(sub_82225278)
  game::LocationScreen* screen = At<game::LocationScreen>(ctx.r3.u32);
  ctx.r3.u64 = game::PollSceneTeardown(g, screen) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82227C30) {
  SBX_LOCATION_FALLBACK(sub_82227C30)
  game::HidePictures(g);
}

extern "C" REX_FUNC(sub_82225200) {
  SBX_LOCATION_FALLBACK(sub_82225200)
  ctx.r3.u64 = game::OpponentHasCard(g) ? 1 : 0;
}

extern "C" REX_FUNC(sub_822268F8) {
  SBX_LOCATION_FALLBACK(sub_822268F8)
  game::Page14(g);
}

// r3 the owner, r4 the file, r5 the kind.
extern "C" REX_FUNC(sub_82229D48) {
  SBX_LOCATION_FALLBACK(sub_82229D48)
  game::LoadPicture(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32);
}

extern "C" REX_FUNC(sub_82227B40) {
  SBX_LOCATION_FALLBACK(sub_82227B40)
  game::ShowPictures(g);
}
extern "C" REX_FUNC(sub_8222A838) {
  SBX_LOCATION_FALLBACK(sub_8222A838)
  game::ResetMovie(g);
}
// r3 the machine.
extern "C" REX_FUNC(sub_82227058) {
  SBX_LOCATION_FALLBACK(sub_82227058)
  game::OnMessage6(g, At<game::FrontEndScreen>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82225C30) {
  SBX_LOCATION_FALLBACK(sub_82225C30)
  game::Page11(g, At<game::FrontEndScreen>(ctx.r4.u32));
}
SBX_LOCATION_TRANSITION(sub_8222ACB0, game::CloseCard(g, started, false))
SBX_LOCATION_TRANSITION(sub_8222AE90, game::CloseCard(g, started, true))

extern "C" REX_FUNC(sub_82226570) {
  SBX_LOCATION_FALLBACK(sub_82226570)
  game::Page1(g);
}
extern "C" REX_FUNC(sub_82227278) {
  SBX_LOCATION_FALLBACK(sub_82227278)
  game::Page2(g);
}
extern "C" REX_FUNC(sub_82227528) {
  SBX_LOCATION_FALLBACK(sub_82227528)
  game::Page6(g, At<game::MessageDispatcher>(ctx.r3.u32));
}
SBX_LOCATION_TRANSITION(sub_82228758, game::Transition27(g, started))
SBX_LOCATION_TRANSITION(sub_8222C2B8, game::Transition13(g, started))
extern "C" REX_FUNC(sub_82226660) {
  SBX_LOCATION_FALLBACK(sub_82226660)
  game::Page3(g);
}
extern "C" REX_FUNC(sub_822267A0) {
  SBX_LOCATION_FALLBACK(sub_822267A0)
  game::Page5(g);
}
extern "C" REX_FUNC(sub_82227368) {
  SBX_LOCATION_FALLBACK(sub_82227368)
  game::Page4(g);
}
SBX_LOCATION_TRANSITION(sub_8222B6E0, game::Transition8(g, started))
SBX_LOCATION_TRANSITION(sub_8222ABE0, game::Transition24(g, started))
SBX_LOCATION_TRANSITION(sub_8222AFD0, game::Transition3(g, started))
SBX_LOCATION_TRANSITION(sub_8222AAC8, game::Transition29(g, started))
SBX_LOCATION_TRANSITION(sub_8222AD50, game::Transition25(g, started))
extern "C" REX_FUNC(sub_82227678) {
  SBX_LOCATION_FALLBACK(sub_82227678)
  game::Page15(g);
}
extern "C" REX_FUNC(sub_822277D0) {
  SBX_LOCATION_FALLBACK(sub_822277D0)
  game::Page12(g);
}
extern "C" REX_FUNC(sub_82227978) {
  SBX_LOCATION_FALLBACK(sub_82227978)
  game::Page13(g);
}

// The texts after a race: answer whether another text follows.
extern "C" REX_FUNC(sub_82224CF0) {
  SBX_LOCATION_FALLBACK(sub_82224CF0)
  ctx.r3.u64 = game::NextResultText(g) ? 1 : 0;
}
extern "C" REX_FUNC(sub_82224E08) {
  SBX_LOCATION_FALLBACK(sub_82224E08)
  ctx.r3.u64 = game::NextResultTextB(g) ? 1 : 0;
}
extern "C" REX_FUNC(sub_82224F28) {
  SBX_LOCATION_FALLBACK(sub_82224F28)
  ctx.r3.u64 = game::NextOpponentText(g) ? 1 : 0;
}
extern "C" REX_FUNC(sub_8222A520) {
  SBX_LOCATION_FALLBACK(sub_8222A520)
  game::Page0(g, At<game::MessageDispatcher>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82228458) {
  SBX_LOCATION_FALLBACK(sub_82228458)
  game::ShowUnlockEntry(g);
}
extern "C" REX_FUNC(sub_82228B20) {
  SBX_LOCATION_FALLBACK(sub_82228B20)
  game::ShowListEntry(g);
}
extern "C" REX_FUNC(sub_82228CD8) {
  SBX_LOCATION_FALLBACK(sub_82228CD8)
  game::ShowOpponentPictures(g);
}
SBX_LOCATION_TRANSITION(sub_8222AF30, game::Transition28(g, started))
SBX_LOCATION_TRANSITION(sub_8222A988, game::Transition0(g, started))
SBX_LOCATION_TRANSITION(sub_8222C5A8, game::Transition17(g, started))

// r3 the machine, r4 the dispatcher.
extern "C" REX_FUNC(sub_82227158) {
  SBX_LOCATION_FALLBACK(sub_82227158)
  game::UnloadScreen(g, At<game::FrontEndScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32));
}

// The archive's loaded callbacks: r4 the file, r6 the screen.
extern "C" REX_FUNC(sub_82226968) {
  SBX_LOCATION_FALLBACK(sub_82226968)
  game::LocationScreen* screen = At<game::LocationScreen>(ctx.r6.u32);
  game::OnPictureLoaded(g, ctx.r4.u32, &screen->pictures_a, &screen->queue_a);
}
extern "C" REX_FUNC(sub_82226AA8) {
  SBX_LOCATION_FALLBACK(sub_82226AA8)
  game::LocationScreen* screen = At<game::LocationScreen>(ctx.r6.u32);
  game::OnPictureLoaded(g, ctx.r4.u32, &screen->pictures_b, &screen->queue_b);
}
SBX_LOCATION_TRANSITION(sub_82228590, game::Transition30(g, started))
extern "C" REX_FUNC(sub_82225310) {
  SBX_LOCATION_FALLBACK(sub_82225310)
  game::ResetView(g, At<game::LocationView>(ctx.r3.u32));
}
SBX_LOCATION_TRANSITION(sub_8222BC78, game::Transition10(g, started))
SBX_LOCATION_TRANSITION(sub_8222B300, game::Transition4(g, started))
SBX_LOCATION_TRANSITION(sub_8222B4E8, game::Transition5(g, started))
SBX_LOCATION_TRANSITION(sub_8222B7C0, game::Transition6(g, started))
SBX_LOCATION_TRANSITION(sub_8222C3B0, game::Transition16(g, started))
SBX_LOCATION_TRANSITION(sub_8222C0C0, game::Transition14(g, started))
// r3 the machine (state 1's handler).
extern "C" REX_FUNC(sub_82229DD8) {
  SBX_LOCATION_FALLBACK(sub_82229DD8)
  game::SetUp(g);
}
// r3 the machine.
extern "C" REX_FUNC(sub_8222CD00) {
  SBX_LOCATION_FALLBACK(sub_8222CD00)
  game::InitStates(g, At<game::FrontEndScreen>(ctx.r3.u32));
}
SBX_LOCATION_TRANSITION(sub_8222B0E8, game::Transition2(g, started))
SBX_LOCATION_TRANSITION(sub_822288E0, game::Transition7(g, started))
SBX_LOCATION_TRANSITION(sub_82227CF8, game::Transition32(g, started))
SBX_LOCATION_TRANSITION(sub_822281F8, game::OpponentResultTexts(g, started, false))
SBX_LOCATION_TRANSITION(sub_82227F50, game::OpponentResultTexts(g, started, true))
SBX_LOCATION_TRANSITION(sub_8222BE40, game::Transition11(g, started))
SBX_LOCATION_TRANSITION(sub_8222B9B8, game::Transition9(g, started))
SBX_LOCATION_TRANSITION(sub_82229380, game::Transition12(g, started))
extern "C" REX_FUNC(sub_822296A8) {
  SBX_LOCATION_FALLBACK(sub_822296A8)
  game::ShowCard(g);
}
extern "C" REX_FUNC(sub_82229C60) {
  SBX_LOCATION_FALLBACK(sub_82229C60)
  game::ShowOpponentSpecs(g);
}

// r3 the machine, r4 the dispatcher.
extern "C" REX_FUNC(sub_8222C6E0) {
  SBX_LOCATION_FALLBACK(sub_8222C6E0)
  game::UpdatePage(g, At<game::FrontEndScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8222CB58) {
  SBX_LOCATION_FALLBACK(sub_8222CB58)
  game::Start(g);
}

extern "C" REX_FUNC(sub_8222C840) {
  SBX_LOCATION_FALLBACK(sub_8222C840)
  game::Update(g);
}

extern "C" REX_FUNC(sub_82228F10) {
  SBX_LOCATION_FALLBACK(sub_82228F10)
  game::ShowOpponentInfo(g);
}

// r3 the model's +4288 (its pose block), r4 the opponent.
extern "C" REX_FUNC(sub_82226080) {
  SBX_LOCATION_FALLBACK(sub_82226080)
  const uint32_t model = ctx.r3.u32 - uint32_t(offsetof(game::SceneModel, draw_flags));
  game::PoseCar(g, At<game::SceneModel>(model), ctx.r4.u32);
}
