// The options screen (the System menu; docs/menus.md) and the controller
// options, in the type 2, 4 and 8 modes (--native_front_end, defined in
// title_screen.cpp).

#include "game/front_end_screens.h"

#include "base/settings.h"
#include "game/menu.h"
#include "game/options_load_save.h"
#include "game/options_pages.h"
#include "game/race_screens.h"
#include "game/type67_screens.h"

#include <cstddef>

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::FrontEndScreen;
using game::ScreenMessage;
using game::Transition;
using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_front_end); }

// The options screen's handlers (guest addresses).
constexpr uint32_t kOnEnter = 0x821B9ED8;         // Options::OnEnter
constexpr uint32_t kOpenMovie = 0x821B8430;       // Options::OpenMovie
constexpr uint32_t kWaitForMovie = 0x821BA0D0;    // Options::WaitForMovie
constexpr uint32_t kStart = 0x821BF6A8;
constexpr uint32_t kDraw = 0x821C6630;            // Options::Draw
constexpr uint32_t kUpdate = 0x821C6728;          // Options::Update
constexpr uint32_t kOnDialogCancel = 0x821B8440;  // Options::OnDialogCancel
constexpr uint32_t kClose = 0x821BB280;           // Options::Close
constexpr uint32_t kOnClosed = 0x821BB390;        // Options::OnClosed
constexpr uint32_t kReenter = 0x821BA140;         // ScreenMachine::Reenter
constexpr uint32_t kLeave = 0x821BB460;           // Options::Leave
constexpr uint32_t kOnLeft = 0x821B8318;          // Options::OnLeft

// The controller options' handlers.
constexpr uint32_t kControllerCreate = 0x821B9630;
constexpr uint32_t kControllerStart = 0x821B9770;
constexpr uint32_t kControllerDraw = 0x821C6468;
constexpr uint32_t kControllerUpdate = 0x821C64D8;
constexpr uint32_t kScreenWait = 0x82274630;      // ScreenMachine::Wait
constexpr uint32_t kControllerOpen = 0x821BABA8;  // ControllerOptions::Open
constexpr uint32_t kControllerLeave = 0x821BE080;
constexpr uint32_t kControllerOnLeft = 0x821B9708;  // ControllerOptions::OnLeft
constexpr uint32_t kDoNothing = Transition::kDoNothing;

constexpr uint32_t kStateOpenMovie = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateShown = 5;
constexpr uint32_t kStateClosing = 7;
constexpr uint32_t kStateWait = 8;
constexpr uint32_t kStateHidden = 9;

#define SBX_OPTIONS_COMMON                                            \
  {0, ScreenMessage::kDraw, kOnEnter, 0},                             \
      {kStateOpenMovie, ScreenMessage::kDraw, kOpenMovie, 2},         \
      {2, ScreenMessage::kDraw, kWaitForMovie, 0},                    \
      {kStateStart, ScreenMessage::kDraw, kStart, kStateShown},       \
      {kStateShown, ScreenMessage::kDraw, kDraw, 0},                  \
      {kStateShown, ScreenMessage::kTick, kUpdate, 0}

#define SBX_OPTIONS_LEAVE                                             \
  {kStateShown, ScreenMessage::kClose, kLeave, 0},                    \
      {kStateHidden, ScreenMessage::kClose, kLeave, 0},               \
      {kStateClosing, ScreenMessage::kClose, kOnLeft, 6}

// Each mode's messages: the dialog's cancel, close, closed and reopen.
constexpr Transition kType2Options[] = {
    SBX_OPTIONS_COMMON,
    {kStateShown, 48, kOnDialogCancel, 0},
    {kStateShown, 13, kClose, kStateWait},
    {kStateWait, ScreenMessage::kWaitDone, kOnClosed, 0},
    {kStateHidden, 14, kReenter, 0},
    SBX_OPTIONS_LEAVE,
};

constexpr Transition kType4Options[] = {
    SBX_OPTIONS_COMMON,
    {kStateShown, 17, kOnDialogCancel, 0},
    {kStateShown, 9, kClose, kStateWait},
    {kStateWait, ScreenMessage::kWaitDone, kOnClosed, 0},
    {kStateHidden, 10, kReenter, 0},
    SBX_OPTIONS_LEAVE,
};

// Type 8's has no dialog cancel, and its closed answers the draw message.
constexpr Transition kType8Options[] = {
    SBX_OPTIONS_COMMON,
    {kStateShown, 22, kClose, kStateWait},
    {kStateWait, ScreenMessage::kDraw, kOnClosed, 0},
    {kStateHidden, 21, kReenter, 0},
    SBX_OPTIONS_LEAVE,
};

#define SBX_CONTROLLER_OPTIONS(close, wait_message, open)                 \
  {0, ScreenMessage::kDraw, kControllerCreate, kStateHidden},             \
      {kStateStart, ScreenMessage::kDraw, kControllerStart, kStateShown}, \
      {kStateShown, ScreenMessage::kDraw, kControllerDraw, 0},            \
      {kStateShown, ScreenMessage::kTick, kControllerUpdate, 0},          \
      {kStateShown, close, kDoNothing, kStateWait},                       \
      {kStateWait, wait_message, kScreenWait, 0},                         \
      {kStateHidden, open, kControllerOpen, 0},                           \
      {kStateShown, ScreenMessage::kClose, kControllerLeave, 0},          \
      {kStateHidden, ScreenMessage::kClose, kControllerLeave, 0},         \
      {kStateClosing, ScreenMessage::kClose, kControllerOnLeft, 6}

constexpr Transition kType2ControllerOptions[] = {
    SBX_CONTROLLER_OPTIONS(15, ScreenMessage::kWaitDone, 16)};
constexpr Transition kType4ControllerOptions[] = {
    SBX_CONTROLLER_OPTIONS(11, ScreenMessage::kWaitDone, 12)};
constexpr Transition kType8ControllerOptions[] = {
    SBX_CONTROLLER_OPTIONS(24, ScreenMessage::kDraw, 23)};

}  // namespace

void game::InitType2Options(Guest& g, FrontEndScreen* screen) {
  // 976-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};
  AddTransitionsOnFrame(g, screen, kType2Options, kSlots, 976);
}
void game::InitType4Options(Guest& g, FrontEndScreen* screen) {
  // 992-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};
  AddTransitionsOnFrame(g, screen, kType4Options, kSlots, 992);
}
void game::InitType8Options(Guest& g, FrontEndScreen* screen) {
  // 912-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{452, 484}, {164, 548}, {420, 804}, {228, 612}, {356, 740}, {292, 676}, {132, 516}, {196, 580}, {260, 644}, {324, 708}, {388, 772}, {100, 836}};
  AddTransitionsOnFrame(g, screen, kType8Options, kSlots, 912);
}
void game::InitType2ControllerOptions(Guest& g, FrontEndScreen* screen) {
  // 800-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{388, 420}, {164, 484}, {292, 612}, {228, 548}, {356, 676}, {132, 452}, {196, 516}, {260, 580}, {324, 644}, {100, 708}};
  AddTransitionsOnFrame(g, screen, kType2ControllerOptions, kSlots, 800);
}
void game::InitType4ControllerOptions(Guest& g, FrontEndScreen* screen) {
  // 800-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{388, 420}, {164, 484}, {292, 612}, {228, 548}, {356, 676}, {132, 452}, {196, 516}, {260, 580}, {324, 644}, {100, 708}};
  AddTransitionsOnFrame(g, screen, kType4ControllerOptions, kSlots, 800);
}
void game::InitType8ControllerOptions(Guest& g, FrontEndScreen* screen) {
  // 800-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{388, 420}, {164, 484}, {292, 612}, {228, 548}, {356, 676}, {132, 452}, {196, 516}, {260, 580}, {324, 644}, {100, 708}};
  AddTransitionsOnFrame(g, screen, kType8ControllerOptions, kSlots, 800);
}

#define SBX_OPTIONS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();             \
  if (!On()) {                     \
    __imp__##name(ctx, base);      \
    return;                        \
  }                                \
  Guest g(ctx, base);

// The Inits: Type2, Type4 and Type8 ControllerOptions::Init and Options::Init.
#define SBX_OPTIONS_INIT(address, function)         \
  extern "C" REX_FUNC(sub_##address) {              \
    SBX_OPTIONS_FALLBACK(sub_##address)             \
    game::function(g, At<FrontEndScreen>(ctx.r3.u32)); \
  }
SBX_OPTIONS_INIT(821C6AB8, InitType2ControllerOptions)
SBX_OPTIONS_INIT(821C6FA0, InitType4ControllerOptions)
SBX_OPTIONS_INIT(821C7488, InitType8ControllerOptions)
SBX_OPTIONS_INIT(821C8340, InitType2Options)
SBX_OPTIONS_INIT(821C8998, InitType4Options)
SBX_OPTIONS_INIT(821C8FF0, InitType8Options)

// ---- The controls pages' helpers: button and analog codes, their cycles
// and clashes, and the left or right step.

namespace {

using game::MenuCursor;
using game::OptionsScreen;
using guest::i32_be;
using guest::u32_be;

// The OK/Default row on the buttons and analog pages.
constexpr int32_t kButtonsBottomRow = 13;
constexpr int32_t kAnalogBottomRow = 7;

OptionsScreen* Options() { return At<OptionsScreen>(*At<u32_be>(game::kOptionsScreen)); }
OptionsScreen* ControllerSettings() {
  return At<OptionsScreen>(*At<u32_be>(game::kControllerSettings));
}
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(game::kOptionsCursor)); }

// Options::StepButtons and StepAnalog: the cursor's left or right kept; on
// the bottom row it moves between OK and Default. True when it was taken.
bool StepColumn(i32_be OptionsScreen::*step, int32_t bottom_row) {
  const MenuCursor* cursor = Cursor();
  const int32_t direction = cursor->side;
  const int32_t row = cursor->row;
  Options()->*step = 0;
  if (direction == -1) {
    Options()->*step = -1;
    if (row != bottom_row) {
      return true;
    }
    if (Options()->bottom_column == 1) {
      Options()->bottom_column = 0;
      return true;
    }
  } else if (direction == 1) {
    Options()->*step = 1;
    if (row != bottom_row) {
      return true;
    }
    if (Options()->bottom_column == 0) {
      Options()->bottom_column = 1;
      return true;
    }
  }
  return false;
}

// Controls::CycleButton and the like: the code after (step 1) or before (-1)
// `code` in the list, wrapping; a code not in the list counts as before the
// first.
template <size_t N>
int32_t Cycle(const int32_t (&codes)[N], int32_t code, int32_t step) {
  int32_t index = -1;
  for (int32_t i = 0; i < int32_t(N); i++) {
    if (codes[i] == code) {
      index = i;
      break;
    }
  }
  int32_t next = index + step;
  if (next > int32_t(N) - 1) {
    next = 0;
  }
  if (next < 0) {
    next = int32_t(N) - 1;
  }
  return codes[next];
}

constexpr int32_t kButtonCodes[] = {2, 3, 4, 5, 6, 7, 12, 13, 14, 15, 16};
constexpr int32_t kButtonPairCodes[] = {0, 1};
constexpr int32_t kWideButtonCodes[] = {2, 3, 4, 5, 6, 7, 12, 13, 14, 15, 16, 8, 9, 10, 11};
constexpr int32_t kAnalogCodes[] = {17, 18, 2, 3, 4, 5, 14};

// Controls::ButtonIndex: a button code's row (-1 none).
constexpr int8_t kButtonIndexes[31] = {-1, -1, -1, -1, -1, -1, -1, 2,  4,  3,  5,  -1, 14, 7, 6, 13,
                                       12, 16, 1,  -1, -1, -1, 9,  11, 15, 0,  -1, -1, -1, 8,  10};
// Controls::ButtonCode: a row's button code, from row -1 (0 outside).
constexpr int8_t kButtonCodesByRow[20] = {0,  25, 18, 7,  9,  8,  10, 14, 13, 29,
                                          22, 30, 23, 16, 15, 12, 24, 17, 16, 15};
// Controls::AnalogIndex: an analog code's row (-1 none).
constexpr int8_t kAnalogIndexes[31] = {-1, -1, -1, -1, -1, -1, -1, 2,  4,  3,  5,  -1, 14, -1, -1, 18,
                                       17, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
// Controls::AnalogPicture: an analog code's picture, from code -1 (-1 none).
constexpr int8_t kAnalogPictures[20] = {-1, -1, -1, 2, 3, 4, 5, -1, -1, -1,
                                        -1, -1, -1, 0, 1, 10, -1, -1, 0, 1};

int32_t ButtonIndex(uint32_t code) { return code < 31 ? kButtonIndexes[code] : -1; }
int32_t ButtonCode(int32_t row) {
  return uint32_t(row + 1) < 20 ? kButtonCodesByRow[row + 1] : 0;
}
int32_t AnalogIndex(uint32_t code) { return code < 31 ? kAnalogIndexes[code] : -1; }
int32_t AnalogPicture(int32_t code) {
  return uint32_t(code + 1) < 20 ? kAnalogPictures[code + 1] : -1;
}

// Options::IsAnalogTaken: another analog slot holds slot `index`'s code.
bool AnalogTaken(const i32_be (&slots)[7], int32_t index) {
  for (int32_t i = 0; i < 7; i++) {
    if (i != index && slots[i] == slots[index]) {
      return true;
    }
  }
  return false;
}

// Options::HasAnalogClash: two analog slots hold the same code.
bool AnalogClash(const i32_be (&slots)[7]) {
  for (int32_t i = 1; i < 7; i++) {
    for (int32_t j = i; j < 7; j++) {
      if (slots[i - 1] == slots[j]) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace

// Options::StepButtons
extern "C" REX_FUNC(sub_821B89F8) {
  SBX_OPTIONS_FALLBACK(sub_821B89F8)
  ctx.r3.u64 = StepColumn(&OptionsScreen::buttons_step, kButtonsBottomRow) ? 1 : 0;
}

// Options::StepAnalog
extern "C" REX_FUNC(sub_821B90A8) {
  SBX_OPTIONS_FALLBACK(sub_821B90A8)
  ctx.r3.u64 = StepColumn(&OptionsScreen::analog_step, kAnalogBottomRow) ? 1 : 0;
}

// Controls::CycleButton, CycleButtonPair, CycleButtonWide and CycleAnalog:
// r3 the code, r4 the step.
#define SBX_OPTIONS_CYCLE(address, codes)                                          \
  extern "C" REX_FUNC(sub_##address) {                                             \
    SBX_OPTIONS_FALLBACK(sub_##address)                                            \
    ctx.r3.u64 = int64_t(Cycle(codes, int32_t(ctx.r3.u32), int32_t(ctx.r4.u32))); \
  }
SBX_OPTIONS_CYCLE(821B8A98, kButtonCodes)
SBX_OPTIONS_CYCLE(821B8B50, kButtonPairCodes)
SBX_OPTIONS_CYCLE(821B8BC0, kWideButtonCodes)
SBX_OPTIONS_CYCLE(821B9258, kAnalogCodes)

// Controls::ButtonIndex
extern "C" REX_FUNC(sub_821B8E18) {
  SBX_OPTIONS_FALLBACK(sub_821B8E18)
  ctx.r3.u64 = int64_t(ButtonIndex(ctx.r3.u32));
}

// Controls::ButtonCode
extern "C" REX_FUNC(sub_821B8EE0) {
  SBX_OPTIONS_FALLBACK(sub_821B8EE0)
  ctx.r3.u64 = int64_t(ButtonCode(int32_t(ctx.r3.u32)));
}

// Controls::AnalogIndex
extern "C" REX_FUNC(sub_821B8FA8) {
  SBX_OPTIONS_FALLBACK(sub_821B8FA8)
  ctx.r3.u64 = int64_t(AnalogIndex(ctx.r3.u32));
}

// Controls::AnalogPicture
extern "C" REX_FUNC(sub_821B91E0) {
  SBX_OPTIONS_FALLBACK(sub_821B91E0)
  ctx.r3.u64 = int64_t(AnalogPicture(int32_t(ctx.r3.u32)));
}

// The four functions' jump-table cases the recompiler split off: each
// answers its case's value.
#define SBX_OPTIONS_CASE(address, value) \
  extern "C" REX_FUNC(sub_##address) {   \
    SBX_OPTIONS_FALLBACK(sub_##address)  \
    ctx.r3.u64 = int64_t(value);         \
  }
SBX_OPTIONS_CASE(821B8E4C, -1)  // ButtonIndex: codes 0 to 6
SBX_OPTIONS_CASE(821B8F18, 0)   // ButtonCode: row -1
SBX_OPTIONS_CASE(821B8FDC, 2)   // AnalogIndex: code 7
SBX_OPTIONS_CASE(821B9218, -1)  // AnalogPicture: code -1

// Options::IsAnalogTaken and ControllerOptions::IsAnalogTaken: r3 the slot.
extern "C" REX_FUNC(sub_821B9020) {
  SBX_OPTIONS_FALLBACK(sub_821B9020)
  ctx.r3.u64 = AnalogTaken(Options()->analog, int32_t(ctx.r3.u32)) ? 1 : 0;
}
extern "C" REX_FUNC(sub_821B9B18) {
  SBX_OPTIONS_FALLBACK(sub_821B9B18)
  ctx.r3.u64 = AnalogTaken(ControllerSettings()->analog_2p, int32_t(ctx.r3.u32)) ? 1 : 0;
}

// Options::HasAnalogClash and ControllerOptions::HasAnalogClash
extern "C" REX_FUNC(sub_821B9148) {
  SBX_OPTIONS_FALLBACK(sub_821B9148)
  ctx.r3.u64 = AnalogClash(Options()->analog) ? 1 : 0;
}
extern "C" REX_FUNC(sub_821B9BA0) {
  SBX_OPTIONS_FALLBACK(sub_821B9BA0)
  ctx.r3.u64 = AnalogClash(ControllerSettings()->analog_2p) ? 1 : 0;
}

bool game::StepButtons() { return StepColumn(&OptionsScreen::buttons_step, kButtonsBottomRow); }
bool game::StepAnalog() { return StepColumn(&OptionsScreen::analog_step, kAnalogBottomRow); }
bool game::HasAnalogClash() { return AnalogClash(Options()->analog); }
bool game::HasControllerAnalogClash() { return AnalogClash(ControllerSettings()->analog_2p); }
int32_t game::CycleButton(int32_t code, int32_t step) { return Cycle(kButtonCodes, code, step); }
int32_t game::CycleButtonPair(int32_t code, int32_t step) { return Cycle(kButtonPairCodes, code, step); }
int32_t game::CycleButtonWide(int32_t code, int32_t step) { return Cycle(kWideButtonCodes, code, step); }
int32_t game::CycleAnalog(int32_t code, int32_t step) { return Cycle(kAnalogCodes, code, step); }
bool game::IsAnalogTaken(int32_t slot) { return AnalogTaken(Options()->analog, slot); }
bool game::IsControllerAnalogTaken(int32_t slot) {
  return AnalogTaken(ControllerSettings()->analog_2p, slot);
}
int32_t game::AnalogPicture(int32_t code) { return ::AnalogPicture(code); }

// ---- Settings::Read, Write and Reload

namespace {

using game::ControlMap;
using game::SaveOptions;

// Where each of the buttons and analog pages' rows sits in a saved control
// map (Settings::Read; Write puts them back, but player 1's sixth analog row
// to slot 8, where Read takes it from slot 3).
constexpr uint8_t kButtonSlots[13] = {0, 1, 2, 4, 5, 6, 7, 8, 9, 10, 3, 12, 13};
constexpr uint8_t kAnalogSlots[7] = {4, 5, 6, 7, 9, 3, 13};
constexpr uint8_t kAnalogSlotsWrite2P[7] = {4, 5, 6, 7, 9, 8, 13};

// A saved control map's rows into the settings: the map copied to the frame
// record (memcpy, wrapped), each row's slot read through `index`.
template <size_t N>
void ReadMap(Guest& g, uint32_t record, const ControlMap& map, i32_be (OptionsScreen::*rows)[N],
             const uint8_t (&slots)[N], int32_t (*index)(uint32_t)) {
  g.Call(sub_8258CB90, record, AddressOf(&map), 60u);  // memcpy
  const ControlMap* copy = At<ControlMap>(record);
  for (size_t i = 0; i < N; i++) {
    (Options()->*rows)[i] = index(copy->buttons[slots[i]]);
  }
}

// The settings' rows into a saved control map: the map copied to the frame
// record, each row's code (Controls::ButtonCode) put in its slot, the record
// copied back.
template <size_t N>
void WriteMap(Guest& g, uint32_t record, ControlMap& map, const i32_be (OptionsScreen::*rows)[N],
              const uint8_t (&slots)[N]) {
  g.Call(sub_8258CB90, record, AddressOf(&map), 60u);  // memcpy
  ControlMap* copy = At<ControlMap>(record);
  for (size_t i = 0; i < N; i++) {
    copy->buttons[slots[i]] = uint32_t(ButtonCode((Options()->*rows)[i]));
  }
  g.Call(sub_8258CB90, AddressOf(&map), record, 60u);
}

}  // namespace

// Settings::Read: the context from the mode; the current settings from
// player 0's save options; the defaults; the career panel's figures (the
// garage); the effects and music volumes applied.
void game::ReadSettings(Guest& g) {
  guest::StackFrame frame(g.ctx, 224);
  switch (int32_t(*At<i32_be>(game::kGameMode))) {
    case 2: Options()->context = 1; break;
    case 4: Options()->context = 0; break;
    case 6: Options()->context = 2; break;
    case 7: Options()->context = 3; break;
    case 8: Options()->context = 4; break;
    default: break;
  }
  const SaveData* save = SaveDataOf(0);
  Options()->track_shown = save->unknown_4 | ((save->bits_6092 >> 5) & 1);
  const SaveOptions& saved = save->options;
  OptionsScreen* options = Options();
  for (int i = 0; i < 4; i++) {
    options->current_hud[i] = int32_t(saved.unknown_0[i]);
  }
  options->current_music_volume = int8_t(saved.music_volume);
  options->current_effects_volume = int8_t(saved.effects_volume);
  for (int i = 0; i < 3; i++) {
    options->current_sliders[i] = int8_t(saved.feels[0][i]);
    options->current_sliders_2p[i] = int8_t(saved.feels[1][i]);
  }
  const uint32_t record = frame.Local(96);
  ReadMap(g, record, saved.maps[0], &OptionsScreen::current_buttons, kButtonSlots, ButtonIndex);
  ReadMap(g, record, saved.maps[2], &OptionsScreen::current_buttons_2p, kButtonSlots, ButtonIndex);
  ReadMap(g, record, saved.maps[1], &OptionsScreen::current_analog, kAnalogSlots, AnalogIndex);
  ReadMap(g, record, saved.maps[3], &OptionsScreen::current_analog_2p, kAnalogSlots, AnalogIndex);
  // The defaults: HUD on, volumes 15, sliders 0, the default buttons and
  // analog codes for both players.
  static constexpr int32_t kDefaults[52] = {
      1, 1, 1, 1, 15, 15, 0, 0, 0, 0, 0, 0,
      1, 6, 7, 4, 5, 12, 13, 15, 2, 16, 3, 0, 14,
      1, 6, 7, 4, 5, 12, 13, 15, 2, 16, 3, 0, 14,
      4, 5, 17, 18, 2, 3, 14,
      4, 5, 17, 18, 2, 3, 14};
  options = Options();
  for (size_t i = 0; i < 52; i++) {
    options->defaults[i] = kDefaults[i];
  }
  if (options->context == 1) {
    game::FillCareerInfo(options);
  }
  g.Call(sub_821B80C8, int32_t(int8_t(uint32_t(Options()->current_effects_volume))));  // SoundOptions::SetEffectsVolume
  g.Call(sub_821B8198, int32_t(int8_t(uint32_t(Options()->current_music_volume))));  // SoundOptions::SetMusicVolume
}

// Settings::Write: the current settings into player 0's save options.
void game::WriteSettings(Guest& g) {
  guest::StackFrame frame(g.ctx, 176);
  SaveOptions& saved = SaveDataOf(0)->options;
  const OptionsScreen* options = Options();
  for (int i = 0; i < 4; i++) {
    saved.unknown_0[i] = uint32_t(options->current_hud[i]);
  }
  saved.music_volume = uint8_t(uint32_t(options->current_music_volume));
  saved.effects_volume = uint8_t(uint32_t(options->current_effects_volume));
  for (int i = 0; i < 3; i++) {
    saved.feels[0][i] = uint8_t(uint32_t(options->current_sliders[i]));
    saved.feels[1][i] = uint8_t(uint32_t(options->current_sliders_2p[i]));
  }
  const uint32_t record = frame.Local(80);
  WriteMap(g, record, saved.maps[0], &OptionsScreen::current_buttons, kButtonSlots);
  WriteMap(g, record, saved.maps[2], &OptionsScreen::current_buttons_2p, kButtonSlots);
  WriteMap(g, record, saved.maps[1], &OptionsScreen::current_analog, kAnalogSlots);
  WriteMap(g, record, saved.maps[3], &OptionsScreen::current_analog_2p, kAnalogSlotsWrite2P);
}

// Settings::Reload: the garage's career panel refreshed and its play time
// marked, or type 6's or 7's car list tab cleared; then Settings::Read.
void game::ReloadSettings(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  switch (int32_t(Options()->context)) {
    case 1:
      game::ShowCareerInfo(g);
      g.Call(sub_82111598, SaveDataOf(0));  // PlayTime::Mark
      break;
    case 2: At<game::Type67Car>(game::kType6Car)->tab = -1; break;
    case 3: At<game::Type67Car>(game::kType7Car)->tab = -1; break;
    default: break;
  }
  game::ReadSettings(g);
}

// ---- The options screen's handlers

namespace {

using game::MessageDispatcher;
using game::ScreenPages;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// The mode's message for a handler, by the mode type (2, 4, 6, 7, 8); 0
// none.
uint32_t ModeMessage(uint32_t type2, uint32_t type4, uint32_t type6, uint32_t type7,
                     uint32_t type8) {
  switch (int32_t(Global(game::kGameMode))) {
    case 2: return type2;
    case 4: return type4;
    case 6: return type6;
    case 7: return type7;
    case 8: return type8;
    default: return 0;
  }
}
void PostByMode(MessageDispatcher* dispatcher, uint32_t message) {
  if (message != 0) {
    game::QueueMessage(dispatcher, message);
  }
}

using game::ScreenPagesInit;

using game::ResetCursor;

}  // namespace

// Settings::Reset: the options cleared (the current, edited and default
// settings and the career's info zeroed; no dialogs, no preview).
void game::ResetOptions(Guest& g, OptionsScreen* options) {
  options->unknown_0 = 0;
  g.Call(sub_8258C950, AddressOf(options->current_hud), 0u, 208u);  // memset
  g.Call(sub_8258C950, AddressOf(options->hud), 0u, 208u);
  g.Call(sub_8258C950, AddressOf(options->defaults), 0u, 208u);
  g.Call(sub_8258C950, AddressOf(options->player_name), 0u, 32u);
  options->category = 0;
  options->bottom_column = 0;
  options->wait_ticks = 0;
  options->page_closing = 1;
  options->load_dialog_shown = -1;
  options->load_dialog = -1;
  options->load_kind = -1;
  options->load_ticks = 0;
  options->unknown_684 = 0;
  options->save_dialog_shown = -1;
  options->save_dialog = -1;
  options->save_kind = -1;
  options->save_ticks = 0;
  options->unknown_704 = 0;
}

namespace {

// Options::OnEnter (state 0): the seven blocks, the options reset.
void OnEnter(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  Global(game::kOptionsPages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPagesInit(At<ScreenPages>(Global(game::kOptionsPages)), 0);
  Global(game::kOptionsCursor) = game::AllocPages(g, 68);
  ResetCursor(At<MenuCursor>(Global(game::kOptionsCursor)), 6, 0);
  Global(game::kOptionsScreen) = game::AllocPages(g, 764);
  game::ResetOptions(g, Options());
  Global(game::kOptionsLoadPages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPagesInit(At<ScreenPages>(Global(game::kOptionsLoadPages)), 0);
  Global(game::kOptionsBlock28) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPagesInit(At<ScreenPages>(Global(game::kOptionsBlock28)), 0);
  Global(game::kOptionsDialogCursor) = game::AllocPages(g, 68);
  ResetCursor(At<MenuCursor>(Global(game::kOptionsDialogCursor)), 1, 0);
  Global(game::kOptionsSavePages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPagesInit(At<ScreenPages>(Global(game::kOptionsSavePages)), 0);
  screen->machine.state = screen->open_at_start != 0 ? kStateOpenMovie : kStateHidden;
}

// Options::WaitForMovie (state 2)
void WaitForMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && game::MovieLoaded(game::kOptionsMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateHidden : kStateStart;
  }
}

// Options::Close (state 5, the mode's close message; then state 8): the
// movie finished (and deleted when the mode asked), the mode told.
void Close(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  game::FinishMovie(g, game::FindMovie(game::kOptionsMovie));
  if (screen->deletes_movie != 0) {
    game::DeleteMovie(g, game::kOptionsMovie);
    screen->movie_loaded = 0;
  }
  PostByMode(dispatcher, ModeMessage(15, 11, 28, 25, 24));
}

// Options::OnClosed (state 8): the settings written to the save data, the
// mode's first screen reopened; then wait to be opened again.
void OnClosed(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  {
    guest::StackFrame frame(g.ctx, 112);
    game::WriteSettings(g);
  }
  PostByMode(dispatcher, ModeMessage(6, 8, 6, 5, 6));
  screen->machine.state = kStateHidden;
}

// Options::Leave (states 5 and 9, message 4): the movie deleted, the mode
// told (back to state 7's OnLeft).
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = kStateClosing;
  game::UiMovie* movie = game::FindMovie(game::kOptionsMovie);
  if (AddressOf(movie) != 0) {
    game::FinishMovie(g, movie);
    game::DeleteMovie(g, game::kOptionsMovie);
  }
  PostByMode(dispatcher, ModeMessage(4, 4, 4, 3, 4));
}

// Options::OnLeft (state 7): the menu music stopped and its bank let go,
// the seven blocks freed.
void OnLeft(Guest& g) {
  constexpr uint32_t kAudioManager = 0x826B5960;
  constexpr uint32_t kStopCue = 13;
  constexpr uint32_t kReleaseBank = 5;
  constexpr int32_t kMusicBank = 2;
  guest::StackFrame frame(g.ctx, 160);
  *At<i32_be>(frame.Local(80)) = 0;
  *At<i32_be>(frame.Local(84)) = kMusicBank;
  g.CallVirtual(At<void>(Global(kAudioManager)), kStopCue, frame.Local(84), frame.Local(80));
  *At<i32_be>(frame.Local(88)) = kMusicBank;
  g.CallVirtual(At<void>(Global(kAudioManager)), kReleaseBank, frame.Local(88));
  static constexpr uint32_t kBlocks[] = {
      game::kOptionsPages,        game::kOptionsCursor,       game::kOptionsScreen,
      game::kOptionsLoadPages,    game::kOptionsBlock28,      game::kOptionsDialogCursor,
      game::kOptionsSavePages};
  for (uint32_t block : kBlocks) {
    game::FreePages(g, Global(block));
  }
  for (uint32_t block : kBlocks) {
    Global(block) = 0;
  }
}

}  // namespace

// Options::ClosePage (page 14): the mode's close message (the options' own
// close), every draw until it comes.
void game::OptionsClosePage(MessageDispatcher* dispatcher) {
  PostByMode(dispatcher, ModeMessage(13, 9, 25, 22, 22));
}

// Options::OnEnter
extern "C" REX_FUNC(sub_821B9ED8) {
  SBX_OPTIONS_FALLBACK(sub_821B9ED8)
  OnEnter(g, At<FrontEndScreen>(ctx.r3.u32));
}

// Settings::Reset: r3 the options.
extern "C" REX_FUNC(sub_821B8260) {
  SBX_OPTIONS_FALLBACK(sub_821B8260)
  game::ResetOptions(g, At<OptionsScreen>(ctx.r3.u32));
}

// Options::OpenMovie (state 1): UiMovies::Open of the options' movie.
extern "C" REX_FUNC(sub_821B8430) {
  SBX_OPTIONS_FALLBACK(sub_821B8430)
  g.Call(sub_8211E9C8, game::kOptionsMovie, game::kOptionsMovieAsset);
}

// Options::OnDialogCancel (state 5, the mode's cancel): the load or save
// page closes.
extern "C" REX_FUNC(sub_821B8440) {
  SBX_OPTIONS_FALLBACK(sub_821B8440)
  Options()->dialog_cancelled = 1;
}

// Options::WaitForMovie
extern "C" REX_FUNC(sub_821BA0D0) {
  SBX_OPTIONS_FALLBACK(sub_821BA0D0)
  WaitForMovie(At<FrontEndScreen>(ctx.r3.u32));
}

// Options::ClosePage: r3 the dispatcher.
extern "C" REX_FUNC(sub_821BB888) {
  SBX_OPTIONS_FALLBACK(sub_821BB888)
  game::OptionsClosePage(At<MessageDispatcher>(ctx.r3.u32));
}

// Options::Close, OnClosed and Leave: r3 the machine, r4 the dispatcher.
extern "C" REX_FUNC(sub_821BB280) {
  SBX_OPTIONS_FALLBACK(sub_821BB280)
  Close(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_821BB390) {
  SBX_OPTIONS_FALLBACK(sub_821BB390)
  OnClosed(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_821BB460) {
  SBX_OPTIONS_FALLBACK(sub_821BB460)
  Leave(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// Options::OnLeft
extern "C" REX_FUNC(sub_821B8318) {
  SBX_OPTIONS_FALLBACK(sub_821B8318)
  OnLeft(g);
}

// Settings::Read, Write and Reload
extern "C" REX_FUNC(sub_821BA450) {
  SBX_OPTIONS_FALLBACK(sub_821BA450)
  game::ReadSettings(g);
}
extern "C" REX_FUNC(sub_821B92F0) {
  SBX_OPTIONS_FALLBACK(sub_821B92F0)
  game::WriteSettings(g);
}
extern "C" REX_FUNC(sub_821BF540) {
  SBX_OPTIONS_FALLBACK(sub_821BF540)
  game::ReloadSettings(g);
}
