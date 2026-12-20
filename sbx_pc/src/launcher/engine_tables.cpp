// The engine tables' stock values (see engine_tables.h). Each table's rows
// and fields are in TABLES.xml; the readers' structs are in
// game/course_tables.h, game/part_catalog.h and game/tuning_data.h. The values are the native
// code's (what the original builds on its stack or tests in code), in the Xbox
// byte order.

#include "launcher/engine_tables.h"

#include "launcher/part_addons.h"

#include <array>
#include <bit>
#include <cstddef>

namespace launcher {
namespace {

class Rows {
 public:
  Rows(uint32_t count, uint32_t stride) : bytes_(size_t(count) * stride, 0), stride_(stride) {}

  void U8(uint32_t row, uint32_t offset, uint8_t v) { bytes_[At(row, offset)] = v; }
  void S16(uint32_t row, uint32_t offset, int32_t v) { Put(At(row, offset), uint32_t(v), 2); }
  void S32(uint32_t row, uint32_t offset, int32_t v) { Put(At(row, offset), uint32_t(v), 4); }
  void F32(uint32_t row, uint32_t offset, float v) { Put(At(row, offset), std::bit_cast<uint32_t>(v), 4); }
  std::vector<uint8_t> Take() { return std::move(bytes_); }

 private:
  size_t At(uint32_t row, uint32_t offset) const { return size_t(row) * stride_ + offset; }
  void Put(size_t at, uint32_t v, int size) {
    for (int k = 0; k < size; ++k) {
      bytes_[at + k] = uint8_t(v >> (8 * (size - 1 - k)));
    }
  }

  std::vector<uint8_t> bytes_;
  uint32_t stride_;
};

// --- CourseRoutes: the races on the maps ---

// CourseRoutes::Get (sub_821000A0) builds this whole table on its stack each
// call: start, up to three lap places and the finish (section, slice; -1
// unused), the path's sections (-1 ends), a float. Routes 8 to 10 are laps of
// section 0.
struct CourseRouteData {
  int16_t places[5][2];
  int16_t sections[40];
  float unknown_180;
};

constexpr CourseRouteData kCourseRoutes[] = {
    // 0
    {{{248, 0}, {258, 79}, {269, 132}, {278, 171}, {247, 0}}, {135, 258, 269, 278, 247, -1}, 5400.0f},
    // 1
    {{{182, 0}, {216, 67}, {204, 244}, {187, 4}, {181, 88}}, {132, 216, 204, 187, 181, -1}, 5400.0f},
    // 2
    {{{114, 0}, {216, 8}, {4, 70}, {139, 6}, {112, 296}}, {130, 216, 4, 139, 112, -1}, 8000.0f},
    // 3
    {{{107, 0}, {92, 169}, {13, 46}, {278, 109}, {105, 152}}, {129, 92, 13, 278, 105, -1}, 8000.0f},
    // 4
    {{{199, 0}, {30, 170}, {31, 16}, {45, 368}, {193, 22}}, {134, 30, 31, 45, 193, -1}, 4000.0f},
    // 5
    {{{187, 0}, {55, 490}, {66, 62}, {75, 320}, {186, 32}}, {133, 55, 66, 75, 186, -1}, 4000.0f},
    // 6
    {{{153, 0}, {251, 76}, {75, 144}, {45, 156}, {151, 16}}, {131, 251, 75, 45, 151, -1}, 12000.0f},
    // 7
    {{{13, 0}, {45, 142}, {61, 14}, {224, 58}, {12, 194}}, {128, 45, 61, 224, 12, -1}, 12000.0f},
    // 8
    {{{0, 10}, {0, 90}, {0, 210}, {2, 244}, {0, 10}}, {-1}, 2000.0f},
    // 9
    {{{0, 10}, {0, 30}, {0, 50}, {0, 70}, {0, 90}}, {-1}, 2000.0f},
    // 10
    {{{0, 10}, {0, 50}, {0, 90}, {0, 150}, {0, 210}}, {-1}, 2000.0f},
    // 11
    {{{294, 10}, {250, 3}, {-1, -1}, {-1, -1}, {-1, -1}},
     {294, 286, 287, 288, 289, 290, 291, 246, 247, 248, 249, 250, -1},
     2000.0f},
    // 12
    {{{294, 10}, {108, 263}, {-1, -1}, {-1, -1}, {-1, -1}},
     {294, 286, 287, 243, 244, 245, 94, 95, 97, 99, 101, 102, 103, 104, 105, 106, 107, 108, -1},
     2000.0f},
    // 13
    {{{231, 48}, {193, 43}, {-1, -1}, {-1, -1}, {-1, -1}},
     {231, 211, 206, 207, 208, 209, 204, 205, 199, 200, 201, 202, 203, 195, 196, 197, 198, 193, -1},
     2000.0f},
    // 14
    {{{231, 48}, {154, 1}, {-1, -1}, {-1, -1}, {-1, -1}},
     {231, 211, 206, 207, 169, 170, 1, 166, 3, 4, 5, 0, 7, 8, 151, 152, 153, 154, -1},
     2000.0f},
    // 15
    {{{157, 2}, {246, 120}, {-1, -1}, {-1, -1}, {-1, -1}},
     {157, 144, 145, 146, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 125, 126, 127, 291, 246, -1},
     2000.0f},
    // 16
    {{{157, 2}, {216, 29}, {-1, -1}, {-1, -1}, {-1, -1}},
     {157, 144, 145, 146, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 122, 123, 124,
      228, 219, 220, 221, 223, 212, 213, 215, 216, -1},
     2000.0f},
    // 17
    {{{21, 18}, {276, 71}, {-1, -1}, {-1, -1}, {-1, -1}}, {21, 18, 19, 25, 26, 27, 28, 275, 276, -1}, 2000.0f},
    // 18
    {{{21, 18}, {193, 43}, {-1, -1}, {-1, -1}, {-1, -1}},
     {21, 18, 19, 25, 26, 23, 24, 204, 205, 199, 200, 201, 202, 203, 195, 196, 197, 198, 193, -1},
     2000.0f},
    // 19
    {{{40, 10}, {187, 0}, {-1, -1}, {-1, -1}, {-1, -1}},
     {40, 38, 42, 44, 45, 46, 50, 48, 49, 198, 193, 194, 187, -1},
     2000.0f},
    // 20
    {{{40, 10}, {154, 1}, {-1, -1}, {-1, -1}, {-1, -1}},
     {40, 38, 42, 44, 45, 46, 50, 51, 52, 264, 265, 266, 267, 268, 269, 270, 271, 232, 233,
      234, 1, 2, 3, 4, 5, 0, 7, 8, 151, 152, 153, 154, -1},
     2000.0f},
    // 21
    {{{78, 12}, {107, 10}, {-1, -1}, {-1, -1}, {-1, -1}},
     {78, 75, 76, 83, 80, 81, 82, 192, 186, 183, 184, 185, 181, 182, 224, 225, 179, 180, 94,
      95, 97, 99, 101, 102, 103, 104, 105, 106, 107, -1},
     2000.0f},
    // 22
    {{{78, 12}, {276, 14}, {-1, -1}, {-1, -1}, {-1, -1}},
     {78, 75, 76, 83, 84, 85, 86, 257, 258, 259, 260, 235, 262, 263, 264, 265, 266, 267, 268,
      269, 270, 271, 232, 273, 274, 275, 276, -1},
     2000.0f},
};
constexpr uint32_t kCourseRouteCount = uint32_t(std::size(kCourseRoutes));

// The row as CourseRouteEntry (game/race_setup.h): 5 x (s16 section, s16
// slice), 40 x s32 sections (-1 from the first -1 on), f32.
std::vector<uint8_t> CourseRoutes() {
  Rows rows(kCourseRouteCount, 184);
  for (uint32_t r = 0; r < kCourseRouteCount; ++r) {
    const CourseRouteData& d = kCourseRoutes[r];
    for (uint32_t k = 0; k < 5; ++k) {
      rows.S16(r, 4 * k, d.places[k][0]);
      rows.S16(r, 4 * k + 2, d.places[k][1]);
    }
    bool ended = false;
    for (uint32_t k = 0; k < 40; ++k) {
      ended = ended || d.sections[k] == -1;
      rows.S32(r, 20 + 4 * k, ended ? -1 : d.sections[k]);
    }
    rows.F32(r, 180, d.unknown_180);
  }
  return rows.Take();
}

// --- CourseRouteRules: how a race on a course route runs ---

// RaceProgress::RouteDistance's walks (game/course_tables.h, RouteWalk).
enum Walk : int32_t { kBranches = 0, kBranchOrder = 1, kLoop = 2, kStartOnly = 3, kSectionList = 4 };

// Routes 0 to 5 follow any of three branches; 6 and 7 one at a time, in order
// (255 pads, compared like the others).
constexpr uint8_t kRouteBranches[6][3] = {
    {2, 6, 255}, {1, 5, 255}, {4, 5, 14}, {3, 6, 13}, {11, 1, 255}, {12, 1, 255}};
constexpr uint8_t kRouteBranchOrder[2][14] = {
    {14, 4, 2, 12, 12, 2, 11, 11, 2, 4, 14, 255, 255, 255},
    {3, 1, 11, 11, 1, 12, 12, 1, 3, 3, 13, 8, 3, 255}};

// place s32, walk s32, branches u8 x 14 (255 unused), 2 bytes unused.
std::vector<uint8_t> CourseRouteRules() {
  Rows rows(kCourseRouteCount, 24);
  for (uint32_t r = 0; r < kCourseRouteCount; ++r) {
    const bool test_course = r >= 8 && r <= 10;  // Race::CourseIndex: place 1
    rows.S32(r, 0, test_course ? 1 : 0);
    int32_t walk = kSectionList;
    const uint8_t* branches = nullptr;
    uint32_t branch_count = 0;
    if (r <= 5) {
      walk = kBranches;
      branches = kRouteBranches[r];
      branch_count = 3;
    } else if (r <= 7) {
      walk = kBranchOrder;
      branches = kRouteBranchOrder[r - 6];
      branch_count = 14;
    } else if (r == 8) {
      walk = kLoop;
    } else if (r <= 10) {
      walk = kStartOnly;
    }
    rows.S32(r, 4, walk);
    for (uint32_t k = 0; k < 14; ++k) {
      rows.U8(r, 8 + k, k < branch_count ? branches[k] : 255);
    }
  }
  return rows.Take();
}

// --- StartPositions: Race::StartPosition by route number ---

// section s16, slice s16, course_route s16 (>= 0: that course route's start
// instead), 2 bytes unused. Row 0 is also every route past the rows.
std::vector<uint8_t> StartPositions() {
  constexpr uint32_t kCount = 47;
  // Routes 1 to 13, then 43 to 46.
  constexpr int16_t kFixed[][2] = {{132, 0}, {292, 0}, {229, 0}, {130, 0}, {129, 0}, {131, 0}, {128, 0},
                                   {137, 0}, {134, 0}, {136, 0}, {133, 0}, {42, 30}, {68, 50}};
  constexpr int16_t kFixedLate[][2] = {{0, 10}, {0, 0}, {40, 40}, {40, 400}};
  Rows rows(kCount, 8);
  for (uint32_t route = 0; route < kCount; ++route) {
    int32_t section = 135, slice = 0, course_route = -1;
    if (route >= 1 && route <= 13) {
      section = kFixed[route - 1][0];
      slice = kFixed[route - 1][1];
    } else if (route >= 14 && route <= 19) {
      course_route = int32_t(2 * route - 17);  // 11, 13, ... 21: the parking areas
    } else if (route >= 20 && route <= 42) {
      course_route = int32_t(route - 20);
    } else if (route >= 43 && route <= 46) {
      section = kFixedLate[route - 43][0];
      slice = kFixedLate[route - 43][1];
    }
    if (course_route >= 0) {
      section = 0;
      slice = 0;
    }
    rows.S16(route, 0, section);
    rows.S16(route, 2, slice);
    rows.S16(route, 4, course_route);
  }
  return rows.Take();
}

// --- CoursePlaces: what each place (map) has ---

// variants s32 (its rows in the course table: 3 by the time of day, 1 for
// all), zones s32 (route zones: the expressway signs, place names and free
// run camera zones), tv_cameras s32 (TV camera zones and the race-start
// view), start section s16, start slice s16 (where a race on it starts when
// its route belongs to another place).
std::vector<uint8_t> CoursePlaces() {
  struct Place {
    int32_t variants, zones, tv_cameras;
    int16_t start_section, start_slice;
  };
  constexpr Place kPlaces[8] = {
      {3, 1, 1, 135, 0},  // 0: the race map (Race::StartPosition's default start)
      {1, 0, 0, 0, 10},   // 1: the test course (route 43's start)
      {1, 0, 0, 0, 0},    // 2-7: the front end's parking area scenes
      {1, 0, 0, 0, 0},  {3, 0, 0, 0, 0}, {3, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {3, 0, 0, 0, 0},
  };
  Rows rows(8, 16);
  for (uint32_t p = 0; p < 8; ++p) {
    rows.S32(p, 0, kPlaces[p].variants);
    rows.S32(p, 4, kPlaces[p].zones);
    rows.S32(p, 8, kPlaces[p].tv_cameras);
    rows.S16(p, 12, kPlaces[p].start_section);
    rows.S16(p, 14, kPlaces[p].start_slice);
  }
  return rows.Take();
}

// --- CourseScenery: what a course switches on the map, by course number ---

// layout_mode8 s32 (Race::CourseLayout in race mode 8; -1 none), layout s32
// (race modes 3, 4, 7 and stage type 1), points_modes_4_7 s16 and
// points_mode_3 s16 (the point list entry PointList::IsEntryOn turns on in
// those race modes; -1 none), walls s16 x 4 (the switched wall kinds of
// 16-41 the course keeps; -1 unused). Courses 8-10 (the test course) none.
std::vector<uint8_t> CourseScenery() {
  constexpr int32_t kMode8[8] = {16, 17, 18, 19, 23, 23, 22, 23};
  constexpr int32_t kLayouts[23] = {16, 17, 18, 19, 20, 21, 22, 23, -1, -1, -1, 4,
                                    5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15};
  // The wall kinds IgnoresWall keeps for each course.
  constexpr int16_t kWalls[23][2] = {{16, -1}, {17, -1}, {18, -1}, {19, -1}, {20, 23}, {21, 23}, {22, -1},
                                     {23, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {30, -1}, {31, -1}, {32, -1},
                                     {33, -1}, {34, -1}, {35, -1}, {36, -1}, {37, -1}, {40, -1}, {41, -1},
                                     {38, -1}, {39, -1}};
  Rows rows(kCourseRouteCount, 20);
  for (uint32_t c = 0; c < kCourseRouteCount; ++c) {
    rows.S32(c, 0, c < 8 ? kMode8[c] : -1);
    rows.S32(c, 4, kLayouts[c]);
    rows.S16(c, 8, c <= 7 ? int32_t(c) : -1);
    // Entries 8-15 courses 11-18; 16-19 courses 21, 22, 19, 20.
    int32_t mode_3 = -1;
    if (c >= 11 && c <= 18) {
      mode_3 = int32_t(c) - 3;
    } else if (c == 19 || c == 20) {
      mode_3 = int32_t(c) - 1;
    } else if (c == 21 || c == 22) {
      mode_3 = int32_t(c) - 5;
    }
    rows.S16(c, 10, mode_3);
    rows.S16(c, 12, kWalls[c][0]);
    rows.S16(c, 14, kWalls[c][1]);
    rows.S16(c, 16, -1);
    rows.S16(c, 18, -1);
  }
  return rows.Take();
}

// --- SceneryAreas: Scenery::LimitLargeModels' threshold per area ---

// place s32 (-1 every place), area s32, large_from s32 (the area's models from
// this number on are large). The stock five apply to every place, as the
// original's table does.
std::vector<uint8_t> SceneryAreas() {
  constexpr int32_t kLargeFrom[5] = {24, 11, 18, 9, 54};
  Rows rows(5, 12);
  for (uint32_t a = 0; a < 5; ++a) {
    rows.S32(a, 0, -1);
    rows.S32(a, 4, int32_t(a));
    rows.S32(a, 8, kLargeFrom[a]);
  }
  return rows.Take();
}

// --- TrackZoneRanges: the route ranges of the race map's 70 track zones ---

// zone s16, start section s16, start slice s16, end section s16, end slice
// s16, fork s16 (-1 none), in each zone's set-up order.
struct ZoneRangeData {
  int16_t zone, start_section, start_slice, end_section, end_slice, fork;
};
constexpr ZoneRangeData kZoneRanges[] = {
    {0, 248, 0, 248, 43, -1},     {1, 186, 113, 183, 25, -1},  {2, 287, 4, 288, 23, -1},
    {3, 288, 24, 289, 24, -1},    {4, 224, 112, 178, 31, -1},  {5, 119, 43, 125, 21, -1},
    {6, 115, 52, 116, 23, -1},    {7, 95, 10, 97, 17, -1},     {8, 139, 10, 139, 51, -1},
    {9, 109, 40, 91, 41, -1},     {10, 6, 12, 6, 53, -1},      {11, 9, 69, 9, 108, -1},
    {12, 2, 17, 2, 25, -1},       {13, 270, 52, 272, 21, -1},  {14, 206, 1, 207, 17, -1},
    {15, 25, 9, 26, 15, -1},      {16, 265, 5, 265, 45, -1},   {17, 199, 1, 200, 25, -1},
    {18, 260, 40, 261, 23, -1},   {19, 203, 127, 171, 17, -1}, {20, 46, 17, 47, 17, -1},
    {21, 252, 94, 253, 17, -1},   {22, 194, 22, 174, 17, -1},  {23, 76, 89, 83, 19, -1},
    {24, 30, 683, 29, 19, -1},    {25, 56, 210, 57, 25, -1},   {26, 276, 81, 277, 23, -1},
    {27, 219, 77, 220, 19, -1},   {28, 140, 19, 142, 9, -1},   {29, 14, 99, 16, 0, -1},
    {30, 33, 5, 35, 13, -1},      {31, 72, 104, 73, 11, -1},   {32, 246, 39, 246, 87, -1},
    {32, 181, 88, 182, 14, -1},   {33, 246, 88, 247, 26, -1},  {33, 181, 25, 181, 87, -1},
    {34, 248, 0, 249, 68, -1},    {34, 186, 113, 185, 25, -1}, {35, 249, 69, 250, 53, -1},
    {36, 251, 14, 251, 93, -1},   {36, 186, 40, 186, 80, -1},  {37, 252, 94, 256, 15, -1},
    {37, 252, 94, 242, 25, 239},  {37, 194, 22, 191, 20, 188}, {37, 194, 22, 177, 25, 174},
    {37, 76, 89, 82, 28, 79},     {37, 76, 89, 257, 0, 83},    {38, 258, 1, 258, 155, -1},
    {38, 193, 55, 194, 21, -1},   {39, 260, 40, 263, 17, 261}, {39, 260, 40, 237, 15, 235},
    {39, 203, 127, 197, 25, 195}, {39, 203, 127, 173, 14, 171}, {39, 46, 17, 49, 26, 47},
    {39, 46, 17, 52, 15, 50},     {40, 264, 45, 264, 120, -1}, {40, 202, 5, 203, 77, -1},
    {41, 265, 5, 267, 17, -1},    {41, 199, 1, 202, 6, -1},    {42, 269, 74, 269, 236, -1},
    {42, 204, 119, 205, 21, -1},  {43, 270, 52, 274, 31, -1},  {43, 270, 52, 234, 9, 232},
    {43, 206, 1, 209, 20, 207},   {43, 206, 1, 1, 2, 168},     {43, 25, 9, 24, 22, 22},
    {43, 25, 9, 28, 30, 26},      {44, 276, 81, 277, 23, -1},  {44, 210, 0, 210, 131, -1},
    {45, 278, 80, 279, 21, -1},   {45, 215, 5, 217, 18, -1},   {46, 223, 41, 212, 3, -1},
    {47, 280, 15, 280, 55, -1},   {47, 281, 15, 281, 55, -1},  {47, 221, 51, 223, 40, -1},
    {47, 222, 51, 223, 40, -1},   {48, 282, 0, 285, 11, -1},   {48, 283, 0, 285, 11, -1},
    {48, 219, 77, 221, 50, -1},   {48, 219, 77, 222, 50, -1},  {49, 286, 0, 286, 50, -1},
    {49, 219, 24, 219, 55, -1},   {50, 287, 4, 290, 7, 288},   {50, 287, 4, 245, 9, 243},
    {50, 225, 17, 227, 13, -1},   {50, 178, 17, 180, 9, -1},   {50, 119, 43, 124, 14, 122},
    {50, 119, 43, 127, 28, 125},  {51, 290, 8, 291, 14, -1},   {51, 224, 112, 94, 25, 243},
    {52, 291, 15, 291, 80, -1},   {52, 224, 75, 224, 110, -1}, {53, 115, 52, 119, 3, 113},
    {53, 95, 10, 103, 17, 96},    {53, 95, 10, 103, 17, 97},   {54, 115, 20, 115, 51, -1},
    {55, 0, 0, 0, 0, -1},         {56, 113, 37, 114, 97, -1},  {56, 105, 145, 106, 36, -1},
    {57, 112, 232, 113, 36, -1},  {57, 107, 10, 107, 78, -1},  {58, 107, 288, 107, 348, -1},
    {59, 111, 112, 111, 257, -1}, {60, 139, 10, 146, 12, 142}, {60, 109, 40, 93, 13, 91},
    {61, 151, 1, 152, 45, -1},    {61, 161, 55, 161, 149, -1}, {62, 6, 12, 8, 69, -1},
    {62, 9, 69, 11, 16, -1},      {63, 5, 20, 5, 90, -1},      {63, 12, 80, 13, 70, -1},
    {64, 17, 27, 19, 13, -1},     {65, 30, 205, 30, 292, -1},  {65, 45, 374, 45, 504, -1},
    {66, 30, 683, 34, 20, 31},    {66, 38, 0, 44, 35, -1},     {67, 55, 258, 55, 476, -1},
    {67, 75, 271, 75, 379, -1},   {68, 56, 75, 56, 181, -1},   {68, 72, 104, 74, 20, 73},
    {69, 56, 210, 58, 35, 57},    {69, 67, 56, 72, 10, 69},    {69, 67, 56, 72, 10, 70},
};
constexpr uint32_t kZoneRangeCount = uint32_t(std::size(kZoneRanges));

std::vector<uint8_t> TrackZoneRanges() {
  Rows rows(kZoneRangeCount, 12);
  for (uint32_t r = 0; r < kZoneRangeCount; ++r) {
    const ZoneRangeData& d = kZoneRanges[r];
    rows.S16(r, 0, d.zone);
    rows.S16(r, 2, d.start_section);
    rows.S16(r, 4, d.start_slice);
    rows.S16(r, 6, d.end_section);
    rows.S16(r, 8, d.end_slice);
    rows.S16(r, 10, d.fork);
  }
  return rows.Take();
}

// --- TvZoneForks: the sections each TV camera zone's range takes at forks ---

// zone s16 (a TvZones row), section s16, in each zone's set-up order.
constexpr int16_t kTvZoneForks[][2] = {
    {8, 247},  {8, 253},  {8, 258},  {8, 261},  {8, 269},  {8, 272},  {8, 277},  {8, 278},  {8, 285},
    {8, 288},  {8, 280},  {8, 282},  {9, 181},  {9, 188},  {9, 194},  {9, 195},  {9, 205},  {9, 207},
    {9, 210},  {9, 213},  {9, 217},  {9, 220},  {9, 221},  {9, 225},  {13, 103}, {13, 106}, {14, 91},
    {16, 9},   {16, 11},  {16, 12},  {16, 15},  {16, 17},  {16, 19},  {17, 26},  {19, 2},   {19, 6},
    {20, 152}, {21, 139}, {21, 142}, {21, 143}, {21, 146}, {22, 113}, {22, 116}, {22, 118}, {25, 31},
    {25, 35},  {25, 37},  {25, 44},  {25, 42},  {25, 46},  {28, 57},  {28, 69},  {28, 71},  {28, 73},
    {28, 74},
};
constexpr uint32_t kTvZoneForkCount = uint32_t(std::size(kTvZoneForks));

std::vector<uint8_t> TvZoneForks() {
  Rows rows(kTvZoneForkCount, 4);
  for (uint32_t r = 0; r < kTvZoneForkCount; ++r) {
    rows.S16(r, 0, kTvZoneForks[r][0]);
    rows.S16(r, 2, kTvZoneForks[r][1]);
  }
  return rows.Take();
}

// --- FreeRunCameraZones: the career free run's 8 camera zones ---

// section s16, slice s16 (where the zone starts), excluded s32 x 2 (sections
// that don't count, 0 none), speed f32, side u32, point f32 x 3. The floats
// are the original's constants.
std::vector<uint8_t> FreeRunCameraZones() {
  struct Zone {
    int16_t section, slice;
    int32_t excluded[2];
    float speed;
    uint32_t side;
    float x, y, z;
  };
  constexpr float kSpeed = 200.0f, kFast = 250.0f;
  constexpr Zone kZones[8] = {
      {249, 71, {0, 0}, kSpeed, 0, -2622.860107421875f, 24.887800216674805f, 889.1799926757812f},
      {278, 47, {0, 0}, kSpeed, 0, -1291.47998046875f, 0.0f, -2545.72998046875f},
      {283, 41, {280, 282}, kSpeed, 1, -523.0130004882812f, 0.0f, -1202.489990234375f},
      {223, 0, {0, 0}, kSpeed, 1, -608.3880004882812f, 1.4375f, -1535.56005859375f},
      {204, 48, {0, 0}, kFast, 0, -2840.010009765625f, 18.125f, -4333.68994140625f},
      {222, 15, {221, 0}, kSpeed, 0, -554.6129760742188f, 0.25f, -1271.18994140625f},
      {54, 78, {0, 0}, kSpeed, 1, -4884.10986328125f, 34.249900817871094f, -836.1519775390625f},
      {56, 102, {0, 0}, kFast, 0, -9055.1796875f, 48.499900817871094f, -480.2980041503906f},
  };
  Rows rows(8, 32);
  for (uint32_t r = 0; r < 8; ++r) {
    const Zone& z = kZones[r];
    rows.S16(r, 0, z.section);
    rows.S16(r, 2, z.slice);
    rows.S32(r, 4, z.excluded[0]);
    rows.S32(r, 8, z.excluded[1]);
    rows.F32(r, 12, z.speed);
    rows.S32(r, 16, int32_t(z.side));
    rows.F32(r, 20, z.x);
    rows.F32(r, 24, z.y);
    rows.F32(r, 28, z.z);
  }
  return rows.Take();
}

// --- ParkingAreaEntries: TrackRoute::SpecialSection's sections ---

// section s16, 2 bytes unused: the section of each parking area's entry (the
// save's place 14 + row), in SpecialSection's order.
std::vector<uint8_t> ParkingAreaEntries() {
  constexpr int16_t kSections[6] = {293, 230, 156, 20, 39, 77};
  Rows rows(6, 4);
  for (uint32_t r = 0; r < 6; ++r) {
    rows.S16(r, 0, kSections[r]);
  }
  return rows.Take();
}

// --- The parts' effect tables (Part*): a performance kind's row by level ---

// Rows level x 2 + engine (0 NA, 1 turbo): the kind's effect fields
// (launcher/part_addons.h, KindInfo::effects), then a data point on the
// torque curve (rpm, PS, width; 0 none). The stock rows are the native code's
// tables (launcher/part_tables.h) and no point.
template <parts::Kind kKind>
std::vector<uint8_t> PartEffects() {
  const parts::KindInfo& info = parts::Info(kKind);
  const uint32_t fields = parts::EffectFieldCount(kKind);
  Rows rows(uint32_t(info.menu) * 2, (fields + 3) * 4);
  for (int32_t level = 0; level < info.menu; ++level) {
    for (uint32_t turbo = 0; turbo < 2; ++turbo) {
      const parts::EffectRow row = parts::StockEffect(kKind, level, turbo != 0);
      for (uint32_t f = 0; f < fields; ++f) {
        rows.F32(uint32_t(level) * 2 + turbo, f * 4, row[f]);
      }
    }
  }
  return rows.Take();
}

constexpr uint32_t PartStride(parts::Kind kind) { return (parts::EffectFieldCount(kind) + 3) * 4; }

// --- The tuning's designer numbers (game/tuning_data.h) ---

// TuningConstants: one row of the numbers the tuning code held as constants.
std::vector<uint8_t> TuningConstants() {
  Rows rows(1, 32);
  rows.F32(0, 0, 3.0f);     // wheel_mass_off: an aftermarket wheel's mass off its axle (TuneWheels)
  rows.F32(0, 4, 1.0f);     // mass_per_inch: added per inch-up (TuneWheels)
  rows.F32(0, 8, 0.05f);    // width_per_inch: the tire's width per inch-up (Tire::InchUp)
  rows.F32(0, 12, 0.002f);  // offset_track: the track per wheel offset (TuneTracks)
  rows.F32(0, 16, 0.002f);  // kit_track: the track per body kit word (TuneAero)
  rows.F32(0, 20, 5.0f);    // no_spoiler_mass: rear mass off with the spoiler taken off (TuneAero)
  rows.F32(0, 24, 10.0f);   // word_152_mass: front mass off with set-up word +152 set (ApplyTuning)
  rows.F32(0, 28, 0.975f);  // curve_dip: a raised torque curve point's cap, of the point before (RaiseTorqueCurve)
  return rows.Take();
}

// CarInchUps: the inch-ups the wheel shop offers, by car id (WheelShop::MaxInchUp's table; 0 past it).
std::vector<uint8_t> CarInchUps() {
  static constexpr int32_t kInchUps[23] = {3, 2, 0, 0, 3, 4, 4, 2, 4, 0, 4, 2, 2, 3, 3, 4, 4, 3, 0, 2, 0, 3, 4};
  Rows rows(23, 4);
  for (uint32_t car = 0; car < 23; ++car) {
    rows.S32(car, 0, kInchUps[car]);
  }
  return rows.Take();
}

// WheelBrands: the wheel shop's brands (WheelNumber's first numbers,
// SetWheelListEnd's last indexes, SetBrandLogo's logos, PlayGroupAnimation's
// tab animations, the brand list's names, SetPrices' prices).
std::vector<uint8_t> WheelBrands() {
  static constexpr int32_t kFirst[18] = {0,   1,   39,  47,  72,  99,  116, 123, 124,
                                         126, 135, 144, 147, 162, 163, 165, 170, 179};
  static constexpr int32_t kLogos[17] = {-1, 30, 7, 26, 15, 17, 16, 20, 21, 19, 18, 22, 0, 12, 29, 31, 36};
  Rows rows(17, 24);
  for (uint32_t brand = 0; brand < 17; ++brand) {
    int32_t tab = 68;
    if (brand == 0 || brand == 7 || brand == 13) {
      tab = 65;
    } else if (brand == 8 || brand == 14) {
      tab = 66;
    } else if (brand == 11) {
      tab = 67;
    }
    rows.S32(brand, 0, kFirst[brand]);
    rows.S32(brand, 4, kFirst[brand + 1] - kFirst[brand]);
    rows.S32(brand, 8, kLogos[brand]);
    rows.S32(brand, 12, tab);
    rows.S32(brand, 16, brand == 0 ? 377 : 1184 + int32_t(brand));
    rows.S32(brand, 20, brand == 0 ? 0 : 50);
  }
  return rows.Take();
}

constexpr std::array kTables = {
    EngineTable{"CourseRoutes", kCourseRouteCount, 184, CourseRoutes},
    EngineTable{"CourseRouteRules", kCourseRouteCount, 24, CourseRouteRules},
    EngineTable{"StartPositions", 47, 8, StartPositions},
    EngineTable{"CoursePlaces", 8, 16, CoursePlaces},
    EngineTable{"CourseScenery", kCourseRouteCount, 20, CourseScenery},
    EngineTable{"SceneryAreas", 5, 12, SceneryAreas},
    EngineTable{"TrackZoneRanges", kZoneRangeCount, 12, TrackZoneRanges},
    EngineTable{"TvZoneForks", kTvZoneForkCount, 4, TvZoneForks},
    EngineTable{"FreeRunCameraZones", 8, 32, FreeRunCameraZones},
    EngineTable{"ParkingAreaEntries", 6, 4, ParkingAreaEntries},
    EngineTable{"PartEngine", 20, PartStride(parts::Kind::kEngine), PartEffects<parts::Kind::kEngine>},
    EngineTable{"PartIntake", 14, PartStride(parts::Kind::kIntake), PartEffects<parts::Kind::kIntake>},
    EngineTable{"PartExhaust", 14, PartStride(parts::Kind::kExhaust), PartEffects<parts::Kind::kExhaust>},
    EngineTable{"PartNitrous", 14, PartStride(parts::Kind::kNitrous), PartEffects<parts::Kind::kNitrous>},
    EngineTable{"PartTransmission", 14, PartStride(parts::Kind::kTransmission), PartEffects<parts::Kind::kTransmission>},
    EngineTable{"PartDrivetrain", 14, PartStride(parts::Kind::kDrivetrain), PartEffects<parts::Kind::kDrivetrain>},
    EngineTable{"PartSuspension", 14, PartStride(parts::Kind::kSuspension), PartEffects<parts::Kind::kSuspension>},
    EngineTable{"PartBrakes", 14, PartStride(parts::Kind::kBrakes), PartEffects<parts::Kind::kBrakes>},
    EngineTable{"PartWeight", 14, PartStride(parts::Kind::kWeight), PartEffects<parts::Kind::kWeight>},
    EngineTable{"TuningConstants", 1, 32, TuningConstants},
    EngineTable{"CarInchUps", 23, 4, CarInchUps},
    EngineTable{"WheelBrands", 17, 24, WheelBrands},
};

}  // namespace

std::span<const EngineTable> EngineTables() { return kTables; }

const EngineTable* FindEngineTable(std::string_view name) {
  for (const EngineTable& t : kTables) {
    if (t.name == name) {
      return &t;
    }
  }
  return nullptr;
}

}  // namespace launcher
