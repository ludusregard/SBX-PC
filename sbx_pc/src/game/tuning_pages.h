// The tuning screen's pages: their plain C++ that
// other files call.

#pragma once

#include "game/car_makers.h"
#include "game/guest_types.h"

namespace game {

// DecalImages::SetSlot (sub_821F6B88): a sticker slot's two nodes and texture
// slots in movie 14 show entry `index` (none: below 0).
void DecalImagesSetSlot(guest::Guest& g, DecalImages* images, int32_t scene, int32_t node_a,
                        int32_t node_b, uint32_t slot_a, uint32_t slot_b, int32_t index,
                        uint32_t first);

// tuning_pages.cpp's helpers the other page files call.
bool DecalImagesAllLoaded(const DecalImages* images);                     // sub_821FC718
void DecalImagesUnloadAll(guest::Guest& g, DecalImages* images);          // sub_82206538
void BindVinylTexture(DecalImages* images, int32_t index, uint32_t page);  // sub_82202818
void KeepListTextures(TuningScreen* screen);                              // sub_821FC918
void SetUpVinylBusyIcon(TuningScreen* screen);                            // sub_821FC6A0
uint32_t TuningPageCursor(const TuningScreen* screen);                    // sub_821CB270
uint32_t TuningPageItemCount(const TuningScreen* screen);                 // sub_821CB2E8
void SetWheelListEnd(TuningScreen* screen);                               // sub_821E6170
uint32_t TuningSlotAvailable(const TuningScreen* screen, int32_t slot);   // sub_821CC6C0

// tuning_menu_pages.cpp's.
// TuningScreen::TestAndSetWheelFlag (sub_821CC4D0): a wheel's owned flag set; the flag before.
int32_t TestAndSetWheelFlag(TuningScreen* screen, int32_t wheel);
// Menu::StepList (sub_821CC708): a menu cursor's step on a list longer than its rows shown.
void MenuStepList(guest::Guest& g, MenuCursor* menu);

// vinyl_editor.cpp's.
void BindVinylTextures(TuningScreen* screen);  // sub_82201E28


// TPB
struct MessageDispatcher;
// tuning_pages.cpp's, called by the vinyl editor's input pages.
void DecalImagesFreeKept(guest::Guest& g, DecalImages* images, int32_t index);  // sub_821FC880
void SetLastImage(TuningScreen* screen);                                         // sub_821FC5D8
void DecalImagesLoad(guest::Guest& g, DecalImages* images, uint32_t asset, int32_t index);  // sub_821F5060
void DecalImagesRequest(guest::Guest& g, DecalImages* images, uint32_t id, uint32_t index);  // sub_821FC970
void DecalImagesFreeTexture(guest::Guest& g, DecalImages* images, int32_t index);  // sub_821FC7E0
void DecalImagesLoadWindow(guest::Guest& g, DecalImages* images, int32_t first, int32_t index,
                           int32_t count, uint32_t kind);                          // sub_821FCC30
void RestoreMovieTexture(DecalImages* images, uint32_t kind, uint32_t slot);       // sub_82205FA0
// `index` brought back into 0 to `count` - 1 by one step at most.
int32_t WrapOnce(int32_t index, int32_t count);
void BeginLayerOrder(TuningScreen* screen);  // sub_821FC4B0
void EndLayerOrder(TuningScreen* screen);    // sub_821FC508
// vinyl_editor.cpp's input pages (TuningScreen::HandleInput calls them).
void InputDecalPosition(guest::Guest& g, TuningScreen* screen);  // sub_82204850
void InputDecalAngle(guest::Guest& g, TuningScreen* screen);     // sub_82204D48
void InputDecalScale(guest::Guest& g, TuningScreen* screen);     // sub_82205120
void InputVinylPages(guest::Guest& g, TuningScreen* screen);     // sub_82202970
void InputVinylLayers(guest::Guest& g, TuningScreen* screen);    // sub_82206AE0
void InputLayerActions(guest::Guest& g, TuningScreen* screen);   // sub_82207538
void InputLayerEdit(guest::Guest& g, TuningScreen* screen);      // sub_82202F10
void InputLayerOrder(guest::Guest& g, TuningScreen* screen);     // sub_82207FB8
void LoadDecalImages(guest::Guest& g, TuningScreen* screen);     // sub_821FCF50
// vinyl_editor.cpp's view page, tuning_menu_pages.cpp's and sticker_editor.cpp's
// input pages and tuning_pages.cpp's image update, for HandleInput.
void InputVinylView(guest::Guest& g, TuningScreen* screen);       // sub_82200D38
void DecalImagesUpdate(guest::Guest& g, DecalImages* images);      // sub_821FC768
void InputCategories(guest::Guest& g, TuningScreen* screen);      // sub_821D4F10
void InputOptions(guest::Guest& g, TuningScreen* screen);         // sub_821D65A0
void InputWheelParts(guest::Guest& g, TuningScreen* screen);      // sub_821EC6E0
void InputInches(guest::Guest& g, TuningScreen* screen);          // sub_821ED1F8
void InputLightGroups(guest::Guest& g, TuningScreen* screen);     // sub_821ED670
void InputLightKinds(guest::Guest& g, TuningScreen* screen);      // sub_821ED938
void InputInteriorList(guest::Guest& g, TuningScreen* screen);    // sub_821EECE8
void InputPickSlot(guest::Guest& g, TuningScreen* screen);        // sub_821EFAA0
void InputRemoveSlot(guest::Guest& g, TuningScreen* screen);      // sub_821EFDD8
void LeaveTuningScreen(guest::Guest& g, TuningScreen* screen,
                       MessageDispatcher* dispatcher);            // sub_821E09B0
void EnterEditor(guest::Guest& g, TuningScreen* screen);          // sub_821D6938
void LeaveEditor(guest::Guest& g, TuningScreen* screen);          // sub_821D6AB0
void BackToItems(guest::Guest& g, TuningScreen* screen);          // sub_821D6C00
void InputStickerAreas(guest::Guest& g, TuningScreen* screen);    // sub_821F9E80
void InputStickerSlots(guest::Guest& g, TuningScreen* screen);    // sub_821F7370
void InputStickerOperate(guest::Guest& g, TuningScreen* screen);  // sub_821F7648
void InputStickerEdit(guest::Guest& g, TuningScreen* screen);     // sub_821F7928
void InputStickerOrder(guest::Guest& g, TuningScreen* screen);    // sub_821FA058
void InputStickerPicker(guest::Guest& g, TuningScreen* screen);   // sub_821FA3B0
void InputStickerMove(guest::Guest& g, TuningScreen* screen);     // sub_821F7CC0
void InputStickerRotate(guest::Guest& g, TuningScreen* screen);   // sub_821F8048
void InputStickerScale(guest::Guest& g, TuningScreen* screen);    // sub_821F82D0
void InputStickerView(guest::Guest& g, TuningScreen* screen);     // sub_821F5320
// tuning_menu_pages.cpp's input pages (TPA).
void InputLevels(guest::Guest& g, TuningScreen* screen);           // sub_821D5260
void InputOptionRows(guest::Guest& g, TuningScreen* screen);       // sub_821D60D0
void InputTypes(guest::Guest& g, TuningScreen* screen);            // sub_821D58E0
void InputItems(guest::Guest& g, TuningScreen* screen);            // sub_821DE148
// Other files' natives InputItems calls (TP4; signatures copied from their definitions).
uint32_t TuningLevelCount(const TuningScreen* screen);       // sub_821CAC60
uint32_t TuningTypeCount(const TuningScreen* screen);        // sub_821CACF0
void SetEditorLimits(TuningScreen* screen);                  // sub_821FC560
void LoadVinyls(guest::Guest& g, TuningScreen* screen);      // sub_82202190
void LoadPageLayouts(TuningScreen* screen);                  // sub_822026E0
void ResetStickerEditor(TuningScreen* screen);               // sub_821F6760
void LoadStickers(guest::Guest& g, TuningScreen* screen);    // sub_821F69E0
void InputInteriorModes(guest::Guest& g, TuningScreen* screen);    // sub_821F3EB8
void InputInteriorOptions(guest::Guest& g, TuningScreen* screen);  // sub_821EF058
void InputWheels(guest::Guest& g, TuningScreen* screen);           // sub_821F49A8
void InputLightKind0(guest::Guest& g, TuningScreen* screen);       // sub_821EDDC8
void InputLightKind1(guest::Guest& g, TuningScreen* screen);       // sub_821EE668
void InputPaint(guest::Guest& g, TuningScreen* screen);            // sub_821F35A8
void InputInteriorGrid(guest::Guest& g, TuningScreen* screen);     // sub_821EF450
// tuning_commands.cpp's, called by the wheel page's rows.
struct MovieNode;
void HidePartMarks(guest::Guest& g, TuningScreen* screen);  // sub_821ECA20
void ShowPartMarks(TuningScreen* screen, MovieNode* row, uint32_t group, int32_t index);  // sub_821ECAB0
void SetPartName(guest::Guest& g, TuningScreen* screen);         // sub_821F0388
void PlayGroupAnimation(guest::Guest& g, TuningScreen* screen);  // sub_821ECBD0
void FillPartRows(guest::Guest& g, TuningScreen* screen);        // sub_821F2F18
// TuningScreen::MoveCategory (sub_821CED10, the categories animated),
// PreviewWheels (sub_821DF200), ShowOptionMarks (sub_82201018) and
// HighlightSelectedLayer (sub_82201658).
void MoveCategory(guest::Guest& g, TuningScreen* screen);
void PreviewWheels(guest::Guest& g, TuningScreen* screen);
void ShowOptionMarks(guest::Guest& g, TuningScreen* screen, bool show);
void HighlightSelectedLayer(guest::Guest& g, TuningScreen* screen, bool all);
// TuningScreen::SetLightKind0Bars (sub_821E8638, tuning_menu_pages.cpp),
// StepUnlockedSticker (sub_821F5718) and PlaceStickerNode (sub_821F6480,
// sticker_editor.cpp).
void SetLightKind0Bars(TuningScreen* screen);
int32_t StepUnlockedSticker(const TuningScreen* screen, int32_t sticker, int32_t steps);
struct TuningDecal;
void PlaceStickerNode(guest::Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot,
                      const TuningDecal* decal);
// tuning_menu_input.cpp's.
void HandleTuningInput(guest::Guest& g, TuningScreen* screen,
                       MessageDispatcher* dispatcher);            // sub_821E4D10
// The menu's list movies after a page's input (movie 2).
void MoveItem(guest::Guest& g, TuningScreen* screen);   // sub_821CF1F8
void MoveLevel(guest::Guest& g, TuningScreen* screen);  // sub_821CFF40
void MoveType(guest::Guest& g, TuningScreen* screen);   // sub_821D17D8
void MoveOptionRow(guest::Guest& g, TuningScreen* screen);  // sub_821D2A50
void MoveOption(guest::Guest& g, TuningScreen* screen);     // sub_821D3B18
// The dialogs' yes and the owned flags written back (TPB3).
void StoreOwnedParts(TuningScreen* screen);                    // sub_821DB848
void OnDialogYes(guest::Guest& g, TuningScreen* screen);      // sub_821E0A60
// Other files' natives they call (signatures copied from their definitions).
void MarkOwned(TuningScreen* screen);                              // sub_821CB9D0
void SetCurrentChoice(guest::Guest& g, TuningScreen* screen);      // sub_821E01B0
void StoreVinyls(TuningScreen* screen);                            // sub_82202008
void OnStickerDialogYes(guest::Guest& g, TuningScreen* screen);    // sub_821F8548
void DecalImagesSwapKept(DecalImages* images, int32_t kept_index, int32_t index);  // sub_821FC8D8
void FitSelectedCar(guest::Guest& g, GarageStageHolder* holder, uint8_t level_16,
                    uint8_t level_17);                             // sub_8217B9A8
// The image picker (TP5) and the other files' natives it calls (signatures
// copied from their definitions).
void InputVinylImages(guest::Guest& g, TuningScreen* screen);  // sub_822036F8
void DecalImagesScroll(guest::Guest& g, DecalImages* images, int32_t direction, int32_t first,
                       int32_t count, uint32_t id);                               // sub_821FCE70
void DecalImagesReload(guest::Guest& g, DecalImages* images, uint32_t id, uint32_t index);  // sub_821FCAA0
void SetGroupImage(TuningScreen* screen, uint32_t group);  // sub_821FB700
void SetImageGroup(TuningScreen* screen, int32_t image);   // sub_821FB798
// tuning_menu_pages.cpp's, sticker_editor.cpp's and vinyl_editor.cpp's that
// tuning_commands.cpp and tuning_machine.cpp call.
void SetAeroAvailability(guest::Guest& g, TuningScreen* screen);              // sub_821DC5A0
void AnimateStickerOperate(guest::Guest& g, TuningScreen* screen, bool show);  // sub_821F5838
void SetStickerEditTexts(guest::Guest& g, TuningScreen* screen);              // sub_821F6240
// `index` the list's index.
void ShowStickerListImage(guest::Guest& g, TuningScreen* screen, int32_t sticker,
                          int32_t index);         // sub_821F8778
void SwapOrderTextures(TuningScreen* screen);  // sub_82205D38

}  // namespace game
