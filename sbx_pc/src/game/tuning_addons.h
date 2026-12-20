// The tuning shop's addon part rows (game/part_catalog.h): an item's addon
// parts are choices after its stock ones, on the level pages (performance
// parts) and the type pages (aero parts). The screen's tables hold choices;
// these map an addon choice to its part and level, and stand in for the
// getters and setters that would index the stock tables past their end. Every
// function is a no-op (nullopt, 0, false) for an item without addon parts,
// so the stock shop is the original's.

#pragma once

#include "game/guest_types.h"
#include "launcher/part_addons.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace guest {
struct Guest;
}

namespace game {

struct TuningScreen;
struct UiMovie;
struct MovieNode;

namespace tuning_addons {

// Lists past their rows: an item's choices past the page's ten rows (only
// with addon parts) scroll eight rows at a time, as the engine's level list
// does in the original. The level pages of power items 1 to 3, power train
// items 0 to 3 and the body then go through the scrolled level list (as power
// item 0's); aero's type pages through a scrolled type list (its window row
// type_list_row). With ten choices or fewer the pages are the original's.
inline constexpr uint32_t kPageRows = 10;
// A level page that scrolls: power item 0 and power train item 4 (the
// original's), or a whole list past kPageRows.
bool ScrollsLevels(const TuningScreen* screen);
// Aero's type page with more types than kPageRows.
bool ScrollsTypes(const TuningScreen* screen);

// The menu item's part kind, if the shop offers addon parts for it.
std::optional<launcher::parts::Kind> KindOf(const TuningScreen* screen);
// The item's addon parts the shop shows (in level order; the rows fit).
std::vector<const launcher::parts::PartDef*> PartsOf(const TuningScreen* screen);
// The addon part at `choice`, or null for a stock choice.
const launcher::parts::PartDef* PartOfChoice(const TuningScreen* screen, uint32_t choice);

// Stand-ins for the getters: nullopt for a stock choice.
std::optional<int32_t> Price(TuningScreen* screen);
std::optional<int32_t> Owned(const TuningScreen* screen, uint32_t choice);
std::optional<int32_t> Available(const TuningScreen* screen, uint32_t choice);
// The current choice when the garage car has an addon part of the item fitted.
std::optional<int32_t> CurrentChoice(const TuningScreen* screen);
// MarkOwned: true when the pick is an addon part (marked in the catalog).
bool MarkOwned(TuningScreen* screen);
// After EquipChoice and StoreToGarageCar: an addon choice's level written to
// the garage car's set-up (over the choice number the original wrote).
void AfterEquip(TuningScreen* screen);
void AfterStore(TuningScreen* screen);
// After LoadCurrentChoices: the tables' current choice for each item with an
// addon part fitted (the original copied its level).
void AfterLoadCurrent(TuningScreen* screen);
// A row's text: the part's name string (new text "part.<car>.<key>.name"),
// else none (the caller's numbered label).
std::optional<uint32_t> NameString(const TuningScreen* screen, uint32_t choice);
// An addon part's help line on the level page: its string "part.<car>.<key>.help",
// else none (the stock levels' help is by level and would name another one).
std::optional<std::optional<uint32_t>> HelpString(const TuningScreen* screen, uint32_t choice);

// --- The wheel shop (every car's addon wheels; docs/wheels.md) ---
// The brands are SBX's WheelBrands table (game/tuning_data.h), then the
// packages' addon brands. A brand's addon wheels are models after its stock
// ones, in number order, up to launcher::parts::kBrandWheels models a brand.
// The screen's tables (wheel_prices and wheel_owned) hold 38 entries for each
// of the 17 stock brands; an entry past them (a model from 38, an addon
// brand's) is SBX's own (PriceEntry, OwnedEntry). With no addon wheel every
// function is the stock answer.

// The brands in the list: the stock ones, then the addon brands.
uint32_t BrandCount();
// A brand's stock models (an addon brand's: 0).
int32_t StockModels(uint32_t brand);
// The brand's addon wheels its list shows.
std::vector<const launcher::parts::PartDef*> WheelsOf(uint32_t brand);
// TuningScreen::WheelNumber past the brand's stock models: the addon wheel's number.
std::optional<int32_t> WheelNumber(uint32_t brand, int32_t index);
// SetWheelListEnd: the brand's addon wheels added to its last index.
int32_t AddonWheelCount(uint32_t brand);
// The brand list's name of a brand (a string id), its logo (texture entry,
// -1 none) and its tab animation.
uint32_t BrandName(uint32_t brand);
int32_t BrandLogo(uint32_t brand);
int32_t BrandTabAnimation(uint32_t brand);
// The number whose picture a wheel row shows (an addon wheel's From).
int32_t PictureNumber(int32_t number);
// SetPartName for an addon wheel number: its name ("wheel.<key>.name"), else
// its From wheel's (1000 + From).
std::optional<uint32_t> WheelName(int32_t number);
// A wheel entry's price and owned flag: the screen's tables' for a stock
// brand's first 38 models, else SBX's.
guest::be<int32_t>& PriceEntry(TuningScreen* screen, uint32_t brand, uint32_t model);
guest::be<int32_t>& OwnedEntry(TuningScreen* screen, uint32_t brand, uint32_t model);
int32_t Owned(const TuningScreen* screen, uint32_t brand, uint32_t model);
// After SetPrices, LoadOwnedParts and StoreOwnedParts: the addon entries
// (owned: the save's shared parts in the sidecar, as the stock owned wheel
// bits are the save's).
void SetWheelPrices(TuningScreen* screen);
void LoadWheelsOwned(TuningScreen* screen);
void StoreWheelsOwned(TuningScreen* screen);

}  // namespace tuning_addons

}  // namespace game
