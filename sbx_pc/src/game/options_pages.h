// The options screen's pages and steps (options_pages.cpp), the controls
// helpers they use (options_screen.cpp), and what options_screen.cpp's
// handlers call there. Movie 7's nodes are named by (sub-scene, child).

#pragma once

#include "game/guest_types.h"

namespace game {

struct FrontEndScreen;
struct MessageDispatcher;
struct MovieGroup;
struct OptionsScreen;

// The options' UI movie and its asset.
constexpr uint32_t kOptionsMovie = 7;
constexpr uint32_t kOptionsMovieAsset = 22552;

// [each] the options screen's blocks (Options::OnEnter allocates them).
constexpr uint32_t kOptionsPages = 0x826C7F18;         // ScreenPages
constexpr uint32_t kOptionsCursor = 0x826C7F1C;        // MenuCursor, the pages' rows
constexpr uint32_t kOptionsScreen = 0x826C7F20;        // OptionsScreen
constexpr uint32_t kOptionsLoadPages = 0x826C7F24;     // The load page's sub-pages
constexpr uint32_t kOptionsSavePages = 0x826C7F30;     // The save page's
constexpr uint32_t kOptionsDialogCursor = 0x826C7F2C;  // MenuCursor, their dialogs'
constexpr uint32_t kOptionsBlock28 = 0x826C7F28;       // ScreenPages; nothing known reads it
// The controller options' (player 1's pad, beside the two players' pages).
constexpr uint32_t kControllerPages = 0x826C7F34;   // ScreenPages
constexpr uint32_t kControllerCursor = 0x826C7F38;  // MenuCursor
constexpr uint32_t kControllerSettings = 0x826C7F3C;  // The OptionsScreen they edit
constexpr uint32_t kGameMode = 0x825F3264;            // The mode running (Mode::Create's type).
constexpr uint32_t kTitleOpenedFlag = 0x8262644C;     // front_end_screens.h's kTitleOpened

// Draw's pages and Update's steps (ScreenPages::page and pending).
constexpr int32_t kOptionsPageCategories = 0;
constexpr int32_t kOptionsPageSound = 2;
constexpr int32_t kOptionsPageClose = 14;
constexpr int32_t kOptionsStepWait = 0;
constexpr int32_t kOptionsStepReturn = 5;
constexpr int32_t kOptionsStepMoveCategory = 6;
constexpr int32_t kOptionsStepOpenCategory = 7;
constexpr int32_t kOptionsStepFadeOut = 8;
constexpr int32_t kOptionsStepCloseSound = 16;
constexpr int32_t kOptionsSteps = 49;

// A table the original builds on its frame and indexes by a button code,
// an analog picture or a row: built at the original's place on its frame,
// so an index past it reads the stack as the original's does.
class FrameTable {
 public:
  FrameTable(const guest::StackFrame& frame, uint32_t offset) : base_(frame.Local(offset)) {}
  void Set(int32_t index, int32_t value) { *guest::Element<guest::i32_be>(base_, uint32_t(index)) = value; }
  void Fill(int32_t first, int32_t step, int32_t count) {
    for (int32_t i = 0; i < count; i++) {
      Set(i, first + step * i);
    }
  }
  int32_t operator[](int32_t index) const {
    return *guest::Element<guest::i32_be>(base_, uint32_t(index));
  }

 private:
  uint32_t base_;
};

// ---- options_screen.cpp: the controls helpers

bool IsAnalogTaken(int32_t slot);            // Options::IsAnalogTaken
bool IsControllerAnalogTaken(int32_t slot);  // ControllerOptions::IsAnalogTaken
int32_t AnalogPicture(int32_t code);         // Controls::AnalogPicture
// Options::ClosePage (page 14): the mode's close message.
void OptionsClosePage(MessageDispatcher* dispatcher);
// Settings::Reset (sub_821B8260)
void ResetOptions(guest::Guest& g, OptionsScreen* options);
// Settings::Read, Write and Reload: the options' settings from and to player
// 0's save options.
void ReadSettings(guest::Guest& g);
void WriteSettings(guest::Guest& g);
void ReloadSettings(guest::Guest& g);

bool StepButtons();  // Options::StepButtons (sub_821B89F8)
bool StepAnalog();   // Options::StepAnalog (sub_821B90A8)
// Options::HasAnalogClash and ControllerOptions::HasAnalogClash (sub_821B9148,
// sub_821B9BA0)
bool HasAnalogClash();
bool HasControllerAnalogClash();
// Controls::CycleButton, CycleButtonPair, CycleButtonWide and CycleAnalog
// (sub_821B8A98, sub_821B8B50, sub_821B8BC0, sub_821B9258): the code one
// step on in its list.
int32_t CycleButton(int32_t code, int32_t step);
int32_t CycleButtonPair(int32_t code, int32_t step);
int32_t CycleButtonWide(int32_t code, int32_t step);
int32_t CycleAnalog(int32_t code, int32_t step);

// ---- options_page_input.cpp: Draw's pages 1 to 8 and their helpers

bool HasButtonClash();            // Options::HasButtonClash (sub_821B8D50)
bool HasControllerButtonClash();  // ControllerOptions's (sub_821B99E8)
bool StepSound();                 // Options::StepSound (sub_821BCB00)
void OptionsHudPage(guest::Guest& g);
void SoundPage(guest::Guest& g);
void SlidersPage(guest::Guest& g, bool two_players);
void ButtonsPage(guest::Guest& g);
void ButtonsPage2P(guest::Guest& g);
void AnalogPage(guest::Guest& g);
void AnalogPage2P(guest::Guest& g);
void OptionsStart(guest::Guest& g, MessageDispatcher* dispatcher);  // Options::Start
void ScreenReenter(FrontEndScreen* screen);  // ScreenMachine::Reenter (sub_821BA140)

// ---- options_page_steps.cpp: Update's steps for the pages' moves and
// changes (each called with the step's started word, true once done)

bool LeaveButtons(guest::Guest& g, guest::u32_be* started);       // step 1
bool LeaveAnalog(guest::Guest& g, guest::u32_be* started);        // step 2
bool MoveCategory(guest::Guest& g, guest::u32_be* started);       // step 6
bool MoveHudCursor(guest::Guest& g, guest::u32_be* started);      // step 10
bool MoveSoundCursor(guest::Guest& g, guest::u32_be* started);    // step 14
bool ChangeSoundValue(guest::Guest& g, guest::u32_be* started);   // step 15
bool MoveSlidersCursor(guest::Guest& g, guest::u32_be* started, bool two_players);  // 18, 22
bool ChangeSlider(guest::Guest& g, guest::u32_be* started, bool two_players);       // 19, 23
bool MoveButtonsCursor(guest::Guest& g, guest::u32_be* started);  // step 26
bool ChangeButton(guest::Guest& g, guest::u32_be* started);       // step 27
bool ChangeButton2P(guest::Guest& g, guest::u32_be* started);     // step 31
bool MoveAnalogCursor(guest::Guest& g, guest::u32_be* started);   // step 34
bool ChangeAnalog(guest::Guest& g, guest::u32_be* started);       // step 35
bool ChangeAnalog2P(guest::Guest& g, guest::u32_be* started);     // step 39

// ---- options_pages.cpp

// memcpy (sub_8258CB90, wrapped) of a page's settings.
void CopyBlock(guest::Guest& g, const void* to, const void* from, uint32_t bytes);

void SetCategoryArrow(int32_t y);
void SetHudArrow(int32_t y);
void SetSoundArrow(int32_t y);
void SetSlidersArrow(int32_t y);
void SetSlidersArrow2P(int32_t y);
void ShowVolumeBar(MovieGroup* group, int32_t level);
void ShowVolumeNumber(guest::Guest& g, MovieGroup* group, int32_t level);
void ShowVolumeNumbers(guest::Guest& g);
void ShowVolumeBars();
void ShowMusicName(guest::Guest& g, int32_t track);
void ShowSlider(guest::Guest& g, MovieGroup* group, int32_t value);
void ShowSliderMark(MovieGroup* group, int32_t value);
void ShowSliderNumbers(guest::Guest& g);
void ShowSliderMarks();
void ShowSliderNumbers2P(guest::Guest& g);
void ShowSliderMarks2P();
void ShowControllerSliders(guest::Guest& g);
void ShowControllerSliderMarks();
void ShowButtonPicture(int32_t index);
void ShowAnalogPicture(int32_t index);
void ShowButtonList(guest::Guest& g);
void ShowButtonList2P(guest::Guest& g);
void ShowControllerButtonList(guest::Guest& g);
void ShowAnalogList(guest::Guest& g);
void ShowAnalogList2P(guest::Guest& g);
void ShowControllerAnalogList(guest::Guest& g);
bool IsButtonTaken(int32_t row);            // Options::IsButtonTaken (sub_821B8C98)
bool IsControllerButtonTaken(int32_t row);  // ControllerOptions's (sub_821B9930)
void ShowButtonClashes(guest::Guest& g);
void ShowButtonClashes2P(guest::Guest& g);
void ShowControllerButtonClashes(guest::Guest& g);
void ShowAnalogClashes(guest::Guest& g);
void ShowAnalogClashes2P(guest::Guest& g);
void ShowControllerAnalogClashes(guest::Guest& g);
void ResetNode(int32_t scene, int32_t child);
void ShowPrompts(const int32_t (&first)[3], const int32_t (&second)[3]);
void ShowHudValues();
bool StepHud();
bool StepSliders();  // Options::StepSliders
// The career panel's figures from player 0's save (Settings::Read and
// Options::ShowCareerInfo).
void FillCareerInfo(OptionsScreen* options);
void ShowCareerInfo(guest::Guest& g);     // Options::ShowCareerInfo
void SetUpOptionsMovie(guest::Guest& g);  // Options::SetUpMovie

void SetUpCategoryPage(guest::Guest& g);
void SetUpHudPage(guest::Guest& g);
void SetUpSoundPage(guest::Guest& g);
void SetUpSlidersPage(guest::Guest& g);
void SetUpSlidersPage2P(guest::Guest& g);
void SetUpButtonsPage(guest::Guest& g);
void SetUpButtonsPage2P(guest::Guest& g);
void SetUpAnalogPage(guest::Guest& g);
void SetUpAnalogPage2P(guest::Guest& g);
void SetUpControllerPage0(guest::Guest& g);
void SetUpControllerPage1(guest::Guest& g);
void SetUpControllerPage2(guest::Guest& g);
// Options::SetUpSavePage and SetUpCategory6Page (sub_821C5288, sub_821C5390):
// the load and save pages' set-ups.
void SetUpLoadPage(guest::Guest& g);
void SetUpSavePage(guest::Guest& g);

// Update's steps: called with the step's started word, true once done.
bool RunOptionsStep(guest::Guest& g, int32_t step, guest::u32_be* started);

void CategoryPage(guest::Guest& g);
void SavePage(guest::Guest& g, MessageDispatcher* dispatcher);
void Category6Page(guest::Guest& g, MessageDispatcher* dispatcher);
void StopMusicPreview(guest::Guest& g);
void PlayMusicPreview(guest::Guest& g);
void LeaveSoundPage(guest::Guest& g);
void OptionsDraw(guest::Guest& g, MessageDispatcher* dispatcher);
void OptionsUpdate(guest::Guest& g);

}  // namespace game
