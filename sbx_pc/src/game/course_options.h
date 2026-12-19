// What a course's folder says besides its files: COURSE.xml beside the areas
// file (set file 2) the course is loaded from. Courses ported from other
// games have one (docs/courses.md, "COURSE.xml"); the game's own don't.

#pragma once

#include <cstdint>

namespace game {

// As a course's set files load: reads the COURSE.xml beside archive id
// `areas`, or clears the last course's when there's none.
void LoadCourseOptions(int32_t areas);

// How far its scenery is loaded and drawn, in meters, in place of
// --draw_distance (0: the course doesn't say).
float CourseDrawDistance();

// How far its lamps' glows are drawn, in meters (0: as the game does, 1,000).
// Past the draw distance there's no scenery to hide them.
float CourseLightDistance();

// How far above the player's place the car's reflections are seen from, in
// meters (0: as the game does, some 10 cm over the road). Where a road bends
// up and down more than the game's, that can be under it.
float CourseReflectionLift();

// How much larger than the game's the minimap is drawn (1: as the game does).
float CourseMapZoom();

// The overhead view's height for that zoom. Each update, as the viewports are
// set up again between races.
void ApplyCourseMapZoom();

}  // namespace game
