// The type 2 mode's spec sheet's pages and steps (spec_sheet_pages.cpp);
// power_graph.cpp's Update runs the steps.

#pragma once

#include "game/guest_types.h"

namespace game {

struct MessageDispatcher;

void SpecSheetShowRegion(int32_t region);              // sub_821B6B48
void SpecSheetShowKana(int32_t kana);                  // sub_821B6C40
void SpecSheetShowThreeDigits(const guest::i32_be* digits);  // sub_821B6BA0
void SpecSheetShowFourDigits(const guest::i32_be* digits);   // sub_821B6C98
void SpecSheetShowPlate(guest::Guest& g, const int8_t* plate);  // sub_821B6D40
void SpecSheetPage(guest::Guest& g);                   // page 0, sub_821B67A8
void SpecSheetLeave(MessageDispatcher* dispatcher);    // page 1, sub_821B6A40
void SpecSheetDraw(guest::Guest& g, MessageDispatcher* dispatcher);  // sub_821B6E40
// The steps: the started word; true once done.
bool SpecSheetOpen(guest::Guest& g, guest::u32_be* started);   // step 0, sub_821B7378
bool SpecSheetClose(guest::Guest& g, guest::u32_be* started);  // step 1, sub_821B6AA0

}  // namespace game
