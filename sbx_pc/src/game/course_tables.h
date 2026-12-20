// The course tables: what the native code reads about courses, in one place.
// The course table (Courses, the image's) and SBX's own course tables
// (TABLES.xml, Source="engine"; launcher/engine_tables.h): CourseRoutes, the
// races on the maps; CourseRouteRules, how each one runs (its place, its
// progress walk); StartPositions, by route number; CoursePlaces, what each map
// has; CourseScenery, what each course switches on the map (layout, point
// list, walls); SceneryAreas, the large-model threshold per area. Every native
// reader of these goes through here (docs/courses.md, "The course tables").
// The race map's zone tables (TrackZoneRanges, TvZoneForks,
// FreeRunCameraZones, ParkingAreaEntries) are read where they're set up, with
// the rows below.
//
// With the stock tables every function returns what the code it replaces did.
// Rows a mod package adds to CourseRoutes and CourseRouteRules are new races
// (course numbers from 23 on); their own route (route 48) is kAddedOwnRoute +
// the course number, since the stock formula (course + 20) would land on the
// fixed starts from 43 on.
//
// Two debug settings (F4, Game > Debugging):
//   debug_course_map          a course table row (place x 3 + variant) loaded
//                             as the map of the menus' free run, at that place's
//                             start (CoursePlaces); off by default.
//   debug_time_attack_course  a CourseRoutes row raced by the menus' time
//                             attack in place of the picked course; -1 off.

#pragma once

#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/track_route.h"

#include <cstdint>

namespace guest {
struct Guest;
}

namespace game {

// The course table's row (Courses): its header and its record.
struct CourseTableEntry {
  u32_be header;
  u32_be record;
};
GUEST_SIZE(CourseTableEntry, 8);

// RaceProgress::RouteDistance's walks (CourseRouteRules walk).
enum class RouteWalk : int32_t {
  kBranches = 0,     // links on any of the first three branches
  kBranchOrder = 1,  // the branches in order
  kLoop = 2,         // links ahead, a loop to the finish
  kStartOnly = 3,    // the start alone
  kSectionList = 4,  // CourseRoutes' sections
};

struct CourseRouteRule {
  i32_be place;
  i32_be walk;
  uint8_t branches[14];  // 255 unused
  uint8_t unused_22[2];
};
GUEST_SIZE(CourseRouteRule, 24);

struct StartPositionRow {
  i16_be section;
  i16_be slice;
  i16_be course_route;  // >= 0: that course route's start
  uint8_t unused_6[2];
};
GUEST_SIZE(StartPositionRow, 8);

struct CoursePlaceRow {
  i32_be variants;
  i32_be zones;
  i32_be tv_cameras;
  track_route::Place start;
};
GUEST_SIZE(CoursePlaceRow, 16);

struct CourseSceneryRow {
  i32_be layout_mode8;      // race mode 8's course layout (-1 none)
  i32_be layout;            // race modes 3, 4, 7 and stage type 1's
  i16_be points_modes_4_7;  // the point list entry on (-1 none)
  i16_be points_mode_3;
  i16_be walls[4];          // switched wall kinds kept (-1 unused)
};
GUEST_SIZE(CourseSceneryRow, 20);

struct SceneryAreaRow {
  i32_be place;  // -1 every place
  i32_be area;
  i32_be large_from;
};
GUEST_SIZE(SceneryAreaRow, 12);

struct TrackZoneRangeRow {
  i16_be zone;
  track_route::Place start;
  track_route::Place end;
  i16_be fork;  // -1 none
};
GUEST_SIZE(TrackZoneRangeRow, 12);

struct TvZoneForkRow {
  i16_be zone;
  i16_be section;
};
GUEST_SIZE(TvZoneForkRow, 4);

struct FreeRunCameraZoneRow {
  track_route::Place start;
  i32_be excluded[2];  // 0 none
  f32_be speed;
  u32_be side;
  f32_be point[3];
};
GUEST_SIZE(FreeRunCameraZoneRow, 32);

struct ParkingAreaEntryRow {
  i16_be section;
  uint8_t unused_2[2];
};
GUEST_SIZE(ParkingAreaEntryRow, 4);

namespace courses {

// Course numbers from here on are rows mod packages added (none in the stock
// game); the save keeps records for courses below kSaveRecordCourses only.
inline constexpr int32_t kStockRoutes = 23;
inline constexpr int32_t kSaveRecordCourses = 11;
// An added course's own route (route 48): this + the course number.
inline constexpr int32_t kAddedOwnRoute = 4096;

// CourseRoutes' rows, stock and added.
int32_t RouteCount();
// CourseRoutes::Get's entry for `course` (0 to RouteCount() - 1).
CourseRouteEntry RouteOf(int32_t course);
// Null past CourseRouteRules' rows.
const CourseRouteRule* RuleOf(int32_t course);
// The walk; past the rows the section list (as the original: any course
// number but 0-10).
RouteWalk WalkOf(int32_t course);

// Route::Set's route 48: course + 20, or kAddedOwnRoute + course for an added
// course.
int32_t OwnRoute(int32_t course);
// Race::StartPosition.
track_route::Place StartOf(int32_t route);

// The place a race on `course` loads: CourseRouteRules' (0 past its rows; the
// original's test is courses 8-10 or not).
int32_t PlaceOf(int32_t course);
// Race::CourseIndex: the course table row of the race's place and variant.
// The race data's course and variant, or the debug course map.
uint32_t RaceCourseIndex();
// The race's place (the debug course map's when it's on).
int32_t RacePlace();
// The course table's row (stock or added); an index past the rows reads what
// follows the stock rows, as the original.
const CourseTableEntry& EntryOf(uint32_t course_index);
// CoursePlaces' row (null past the rows).
const CoursePlaceRow* PlaceRow(int32_t place);
// The race's place has route zones (signs, place names) / TV cameras.
bool RaceHasZones();
bool RaceHasTvCameras();

// The debug course map: taken when the menus' free run is set up (after the
// race data's reset, which clears it), so the setting changes the next race.
void LatchCourseMap();
void ClearCourseMap();
// The race loads another place than its course's (the course map's): no
// course layout, the place's start.
bool CourseMapMovesPlace();

// The debug time attack course: the course to race for the menu's `picked`.
int32_t TimeAttackCourse(int32_t picked);

// The save has records for `course` (CourseRecords: courses 0-10) and the
// course is as the stock game has it: a stock race a package edits keeps its
// records beside the saves (below), so the save only ever holds stock times.
bool HasSaveRecords(int32_t course);
// The course's CourseRoutes and CourseRouteRules rows are SBX's stock ones.
bool IsStockCourse(int32_t course);

// --- What a course switches on the map (CourseScenery) ---

// Race::CourseLayout's per-course part: the layout in race mode 8 (`mode8`)
// or in race modes 3, 4, 7 and stage type 1; -1 none, and for any course past
// the rows.
int32_t LayoutOf(int32_t course, bool mode8);
// PointList::IsEntryOn's per-course part: `entry` is the course's point list
// entry in race modes 4 and 7 (`mode3` false) or race mode 3.
bool PointListOn(int32_t course, int32_t entry, bool mode3);
// WallQuery::IgnoresWall's per-course part: the course keeps walls of `kind`
// (one of the switched kinds, 16-23 and 30-41).
bool KeepsWall(int32_t course, uint32_t kind);

// --- Areas (SceneryAreas) ---

// At most this many areas a course (set file 2's areas past it aren't used).
inline constexpr uint32_t kMostAreas = 1024;
// No model of the area is large.
inline constexpr uint32_t kNoLargeModels = 0xFFFFFFFF;
// The place whose course table record is `record` (-1 none).
int32_t PlaceOfRecord(uint32_t record);
// Scenery::LimitLargeModels' threshold: the area's models from this number on
// are large. A row for `place` wins over one for every place.
uint32_t LargeModelsFrom(int32_t place, uint32_t area);

// --- The time attack's list (type 6): the stock 8 rows, then the added races ---

// The menus' list rows before the added races.
inline constexpr uint32_t kTimeAttackRows = 8;
// The added races (CourseRoutes rows past the stock ones), listed in order.
uint32_t AddedRaceCount();
// The course number of the list's row (kTimeAttackRows on); -1 past them.
int32_t AddedRaceAt(uint32_t row);
// An added race's name: the string `course.<number>.name` a package gives
// (STRINGS/), else string 0 (blank).
uint32_t AddedRaceName(int32_t course);

// Records for the courses the save has no slots for (added courses, or a
// course past 10 raced in a time attack): local only, never ranked, kept
// beside the saves (the profile's folder, else the saves' content root) in
// course_records.bin, by the race's content (its CourseRoutes and
// CourseRouteRules rows and place) and traffic, so an edited course starts a
// new record. LoadRecord resets `into` (CourseRecord::Reset) when there's none.
void LoadRecord(guest::Guest& g, int32_t course, bool no_traffic, CourseRecord* into);
void StoreRecord(int32_t course, bool no_traffic, const CourseRecord& from);

}  // namespace courses
}  // namespace game
