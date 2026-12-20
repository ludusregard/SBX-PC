// The units the player sees: metric, as the game has them, or imperial.
// Numbers are converted where the game shows them; the language pack's text
// says its units through tags (docs/modding.md, "Unit tags"), resolved by
// Strings::Get. The car's cockpit gauges stay metric.

#pragma once

#include "game/guest_types.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace units {

bool Imperial();

// Display values. Speeds and distances truncate as the game's readouts do;
// the rest round.
uint32_t ShownSpeed(uint32_t kmh);
double ShownSpeed(double kmh);
double ShownDistance(double km);
uint32_t ShownWeight(uint32_t kg);
uint32_t ShownPower(uint32_t ps);
double ShownTorque(double kgm);

// At Archive::Init, once the language is chosen: reads the language's
// ADDON_DATA/LANGUAGE/<code>/UNITS/UNITS.xml (unit rules for text the pack
// doesn't hold, such as the disc's own). `addon` is the ADDON_DATA folder.
void SetLanguage(const std::filesystem::path& addon, const std::string& code);

// The language's imperial texture TOC (LANGUAGE/<code>/UNITS/IMPERIAL/IMPERIAL.xml),
// or empty when there is none. Read at start either way; its pictures are used
// only while Imperial().
std::filesystem::path ImperialTextures(const std::filesystem::path& addon, const std::string& code);

// Strings::Get: `text` itself when it has no tags and no rule applies, else a
// copy with the tags resolved (kept for the session).
uint32_t Resolve(guest::Guest& g, uint32_t id, uint32_t text);

}  // namespace units
