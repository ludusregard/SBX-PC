// Temporary until the addon course registry lands: F4's KD3 tab plays an
// ADDON_DATA course package over the test course's files.
//
// The tab lists ADDON_DATA's course packages (a MOD.xml whose <Course> points
// to a COURSE.xml, read as the launcher reads it), a variant and a car, and
// Load starts a free run on it from the Free Run menu or the garage's top menu
// (quest mode). Before the race is set up, the package's files are served in
// place of the test course's (course table row 3: mesh, route, set files, one
// area of 28 models), as PATCH_DATA's course overrides did, and its COURSE.xml
// gives the options. They stay served (Car Settings' Test Run runs it too)
// until "Restore test course".

#pragma once

#include <cstdint>
#include <filesystem>

namespace guest {
struct Guest;
}

namespace kd3_test {

// F4's KD3 tab (render thread).
void DrawTab();

// Archive::FindLooseFile's wrapper (patch_loader.cpp): the served course's
// game:\ path for archive id `id`, else 0.
uint32_t LoosePath(uint32_t id);

// game/course_options.cpp: the served course's COURSE.xml when `areas` is the
// test course's set file 2 and a course is served, else empty.
std::filesystem::path OptionsFile(uint32_t areas);

// The mode steps (game thread). `idle`: the menu is settled, no dialog open
// (`busy` says what isn't). True when the race is set up: the caller makes
// the mode leave for it.
bool TakeInFreeRunMenu(guest::Guest& g, bool idle, const char* busy);
bool TakeInGarage(guest::Guest& g, bool idle, const char* busy);

}  // namespace kd3_test
