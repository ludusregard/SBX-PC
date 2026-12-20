// The course tables (see course_tables.h).

#include "game/course_tables.h"

#include "base/hash.h"
#include "base/log.h"
#include "base/paths.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/files.h"
#include "game/table_refs.h"
#include "hooks/new_content.h"
#include "launcher/engine_tables.h"
#include "launcher/paths.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

SBX_SETTING_STRING(debug_course_map, "off", "Game", "Debugging",
                   "The map the menus' free run loads: off (the course's own), or a course table row (place x 3 + "
                   "variant: 0-2 the race map by time of day, 3 the test course). The race starts at that place's "
                   "start (CoursePlaces). Takes effect at the next free run.");
SBX_SETTING_INT(debug_time_attack_course, -1, "Game", "Debugging",
                "The course the menus' time attack races, in place of the picked one: -1 off, else a CourseRoutes "
                "row (0-7 the race map's courses, 8-10 the test course's, rows mod packages add from 23). Records "
                "for courses past 10 are kept beside the save, not in it.");

namespace game::courses {
namespace {

using guest::At;

RaceData* Race() { return At<RaceData>(*At<u32_be>(kRaceDataPointer)); }

// The course map taken for the current race (-1: none).
std::atomic<int32_t> g_course_map{-1};

// The menus' free run (Type7ListScreen::SetUpRace).
constexpr uint32_t kFreeRunPlayMode = 3;
constexpr uint32_t kFreeRunRaceMode = 6;

// The course map, while the race is the free run it was taken for.
int32_t CourseMap() {
  const int32_t map = g_course_map.load();
  if (map < 0) {
    return -1;
  }
  const RaceData* race = Race();
  return race->play_mode == kFreeRunPlayMode && race->race_mode == kFreeRunRaceMode ? map : -1;
}

bool InRoutes(int32_t course) { return course >= 0 && course < RouteCount(); }

// --- Local records ---

constexpr char kRecordsMagic[8] = {'S', 'B', 'X', 'C', 'R', 'E', 'C', '1'};
constexpr size_t kRecordBytes = sizeof(CourseRecord);

std::mutex g_records_mutex;
bool g_records_read = false;
std::map<std::pair<uint64_t, uint32_t>, std::vector<uint8_t>> g_records;  // (content, no traffic)

std::filesystem::path RecordsFile() {
  const std::filesystem::path& profile = sbx::paths::ProfileFolder();
  return (profile.empty() ? files::ContentRoot() : profile) / "course_records.bin";
}

// The race's content: the course's rows (as the guest reads them) and place.
uint64_t ContentKey(int32_t course) {
  std::vector<uint8_t> bytes;
  const auto add = [&](const void* p, size_t n) {
    bytes.insert(bytes.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  };
  const CourseRouteEntry route = RouteOf(course);
  add(&route, sizeof(route));
  if (const CourseRouteRule* rule = RuleOf(course)) {
    add(rule, sizeof(*rule));
  }
  return base::Hash64(bytes.data(), bytes.size());
}

// Once: "SBXCREC1", u32 count, then each: u64 content, u32 no traffic, the
// record's 408 bytes (as the guest holds it). Little-endian keys.
void ReadRecords() {
  if (g_records_read) {
    return;
  }
  g_records_read = true;
  std::ifstream in(RecordsFile(), std::ios::binary);
  if (!in) {
    return;
  }
  const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (data.size() < 12 || std::memcmp(data.data(), kRecordsMagic, 8) != 0) {
    SBX_LOG_WARN("courses: {} isn't a course records file; its records aren't used",
                 launcher::Utf8(RecordsFile()));
    return;
  }
  uint32_t count = 0;
  std::memcpy(&count, data.data() + 8, 4);
  size_t at = 12;
  for (uint32_t i = 0; i < count && at + 12 + kRecordBytes <= data.size(); ++i) {
    uint64_t content = 0;
    uint32_t no_traffic = 0;
    std::memcpy(&content, data.data() + at, 8);
    std::memcpy(&no_traffic, data.data() + at + 8, 4);
    g_records[{content, no_traffic}].assign(data.begin() + ptrdiff_t(at + 12),
                                            data.begin() + ptrdiff_t(at + 12 + kRecordBytes));
    at += 12 + kRecordBytes;
  }
}

void WriteRecords() {
  std::vector<uint8_t> data(kRecordsMagic, kRecordsMagic + 8);
  const auto put = [&](const void* p, size_t n) {
    data.insert(data.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  };
  const uint32_t count = uint32_t(g_records.size());
  put(&count, 4);
  for (const auto& [key, record] : g_records) {
    put(&key.first, 8);
    put(&key.second, 4);
    put(record.data(), record.size());
  }
  const std::filesystem::path file = RecordsFile();
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  if (!out) {
    SBX_LOG_ERROR("courses: couldn't write {}", launcher::Utf8(file));
  }
}

}  // namespace

int32_t RouteCount() { return int32_t(tables::kCourseRoutes.Count()); }

CourseRouteEntry RouteOf(int32_t course) { return tables::kCourseRoutes[uint32_t(course)]; }

const CourseRouteRule* RuleOf(int32_t course) {
  if (course < 0 || uint32_t(course) >= tables::kCourseRouteRules.Count()) {
    return nullptr;
  }
  return &tables::kCourseRouteRules[uint32_t(course)];
}

RouteWalk WalkOf(int32_t course) {
  const CourseRouteRule* rule = RuleOf(course);
  return rule ? RouteWalk(int32_t(rule->walk)) : RouteWalk::kSectionList;
}

int32_t OwnRoute(int32_t course) {
  constexpr int32_t kOwnRouteOffset = 20;
  return course >= kStockRoutes && InRoutes(course) ? kAddedOwnRoute + course : course + kOwnRouteOffset;
}

track_route::Place StartOf(int32_t route) {
  if (route >= kAddedOwnRoute && InRoutes(route - kAddedOwnRoute)) {
    return RouteOf(route - kAddedOwnRoute).places[0];
  }
  if (CourseMapMovesPlace()) {
    if (const CoursePlaceRow* place = PlaceRow(RacePlace())) {
      return place->start;
    }
  }
  // Row 0 is every route past the rows (the original's "any other").
  const uint32_t row = route >= 0 && uint32_t(route) < tables::kStartPositions.Count() ? uint32_t(route) : 0;
  const StartPositionRow& start = tables::kStartPositions[row];
  if (start.course_route >= 0 && InRoutes(start.course_route)) {
    return RouteOf(start.course_route).places[0];
  }
  track_route::Place place;
  place.section = start.section;
  place.slice = start.slice;
  return place;
}

int32_t PlaceOf(int32_t course) {
  const CourseRouteRule* rule = RuleOf(course);
  return rule ? int32_t(rule->place) : 0;
}

int32_t RacePlace() {
  const int32_t map = CourseMap();
  return map >= 0 ? map / 3 : PlaceOf(Race()->course);
}

uint32_t RaceCourseIndex() {
  const int32_t map = CourseMap();
  if (map >= 0) {
    return uint32_t(map);
  }
  const RaceData* race = Race();
  const int32_t place = PlaceOf(race->course);
  const CoursePlaceRow* row = PlaceRow(place);
  // A place with one row for every time reads it (the test course's
  // CourseIndex(1, 0)); otherwise the race's variant, unchecked.
  const int32_t variant = row && row->variants == 1 ? 0 : int32_t(race->course_variant);
  return uint32_t(place * 3 + variant);
}

const CourseTableEntry& EntryOf(uint32_t course_index) { return tables::kCourseTable[course_index]; }

const CoursePlaceRow* PlaceRow(int32_t place) {
  if (place < 0 || uint32_t(place) >= tables::kCoursePlaces.Count()) {
    return nullptr;
  }
  return &tables::kCoursePlaces[uint32_t(place)];
}

bool RaceHasZones() {
  const CoursePlaceRow* row = PlaceRow(RacePlace());
  return row == nullptr || row->zones != 0;
}

bool RaceHasTvCameras() {
  const CoursePlaceRow* row = PlaceRow(RacePlace());
  return row == nullptr || row->tv_cameras != 0;
}

void LatchCourseMap() {
  const std::string value = SBX_GET(debug_course_map);
  int32_t map = -1;
  if (!value.empty() && value != "off") {
    char* end = nullptr;
    const long index = std::strtol(value.c_str(), &end, 10);
    if (end != value.c_str() && *end == '\0' && index >= 0 && uint32_t(index) < tables::kCourseTable.Count()) {
      map = int32_t(index);
    } else {
      SBX_LOG_WARN("courses: debug_course_map {} isn't a course table row (0-{}); the course's own map loads",
                   value, tables::kCourseTable.Count() - 1);
    }
  }
  g_course_map.store(map);
  if (map >= 0) {
    SBX_LOG_INFO("courses: the free run loads course table row {} (place {}, variant {})", map, map / 3, map % 3);
  }
}

void ClearCourseMap() { g_course_map.store(-1); }

bool CourseMapMovesPlace() {
  const int32_t map = CourseMap();
  return map >= 0 && map / 3 != PlaceOf(Race()->course);
}

int32_t TimeAttackCourse(int32_t picked) {
  const int32_t course = int32_t(SBX_GET(debug_time_attack_course));
  if (course < 0) {
    return picked;
  }
  if (!InRoutes(course)) {
    SBX_LOG_WARN("courses: debug_time_attack_course {} isn't a CourseRoutes row (0-{}); the picked course runs",
                 course, RouteCount() - 1);
    return picked;
  }
  SBX_LOG_INFO("courses: the time attack races course {} (picked {})", course, picked);
  return course;
}

bool IsStockCourse(int32_t course) {
  if (course < 0 || course >= kStockRoutes) {
    return false;
  }
  // The other disc's map (itc_map): its records and achievements are kept apart.
  if (game::CoursesFromOtherDisc()) {
    return false;
  }
  // Computed once: the tables are set at start.
  static const std::vector<bool> stock = [] {
    std::vector<bool> same(size_t(kStockRoutes), true);
    const auto compare = [&](std::string_view name, const auto& ref) {
      const launcher::EngineTable* table = launcher::FindEngineTable(name);
      if (table == nullptr) {
        return;
      }
      const std::vector<uint8_t> rows = table->stock();
      for (uint32_t c = 0; c < uint32_t(kStockRoutes); ++c) {
        if (c >= ref.Count() || (c + 1) * table->stride > rows.size() ||
            std::memcmp(&ref[c], rows.data() + c * table->stride, table->stride) != 0) {
          same[c] = false;
        }
      }
    };
    compare("CourseRoutes", tables::kCourseRoutes);
    compare("CourseRouteRules", tables::kCourseRouteRules);
    for (int32_t c = 0; c < kStockRoutes; ++c) {
      if (!same[size_t(c)]) {
        SBX_LOG_INFO("courses: course {} is edited: its records are kept beside the saves, not in them", c);
      }
    }
    return same;
  }();
  return stock[size_t(course)];
}

bool HasSaveRecords(int32_t course) {
  return course >= 0 && course < kSaveRecordCourses && IsStockCourse(course);
}

// --- CourseScenery ---

namespace {

const CourseSceneryRow* SceneryRow(int32_t course) {
  if (course < 0 || uint32_t(course) >= tables::kCourseScenery.Count()) {
    return nullptr;
  }
  return &tables::kCourseScenery[uint32_t(course)];
}

}  // namespace

int32_t LayoutOf(int32_t course, bool mode8) {
  const CourseSceneryRow* row = SceneryRow(course);
  if (row == nullptr) {
    return -1;
  }
  return mode8 ? int32_t(row->layout_mode8) : int32_t(row->layout);
}

bool PointListOn(int32_t course, int32_t entry, bool mode3) {
  const CourseSceneryRow* row = SceneryRow(course);
  if (row == nullptr || entry < 0) {
    return false;
  }
  return entry == (mode3 ? int32_t(row->points_mode_3) : int32_t(row->points_modes_4_7));
}

bool KeepsWall(int32_t course, uint32_t kind) {
  const CourseSceneryRow* row = SceneryRow(course);
  if (row == nullptr) {
    return false;
  }
  for (const i16_be& wall : row->walls) {
    if (int32_t(wall) >= 0 && uint32_t(int32_t(wall)) == kind) {
      return true;
    }
  }
  return false;
}

// --- SceneryAreas ---

int32_t PlaceOfRecord(uint32_t record) {
  const uint32_t count = tables::kCourseTable.Count();
  for (uint32_t i = 0; i < count; ++i) {
    if (tables::kCourseTable[i].record == record) {
      return int32_t(i / 3);
    }
  }
  return -1;
}

uint32_t LargeModelsFrom(int32_t place, uint32_t area) {
  uint32_t any = kNoLargeModels;
  const uint32_t count = tables::kSceneryAreas.Count();
  for (uint32_t i = 0; i < count; ++i) {
    const SceneryAreaRow& row = tables::kSceneryAreas[i];
    if (row.area < 0 || uint32_t(int32_t(row.area)) != area) {
      continue;
    }
    if (place >= 0 && row.place == place) {
      return uint32_t(int32_t(row.large_from));
    }
    if (row.place == -1 && any == kNoLargeModels) {
      any = uint32_t(int32_t(row.large_from));
    }
  }
  return any;
}

// --- The time attack's list ---

uint32_t AddedRaceCount() {
  const int32_t count = RouteCount();
  return count > kStockRoutes ? uint32_t(count - kStockRoutes) : 0;
}

int32_t AddedRaceAt(uint32_t row) {
  if (row < kTimeAttackRows || row - kTimeAttackRows >= AddedRaceCount()) {
    return -1;
  }
  return kStockRoutes + int32_t(row - kTimeAttackRows);
}

uint32_t AddedRaceName(int32_t course) {
  const std::string key = "course." + std::to_string(course) + ".name";
  if (const std::optional<uint32_t> id = new_content::Strings().IdOf(key)) {
    return *id;
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) {
    SBX_LOG_WARN("courses: no string {} for the added race's name (STRINGS/); its row is blank", key);
  }
  return 0;
}

void LoadRecord(guest::Guest& g, int32_t course, bool no_traffic, CourseRecord* into) {
  race_setup::ResetCourse(g, into);  // CourseRecord::Reset
  if (!InRoutes(course)) {
    return;
  }
  std::lock_guard lock(g_records_mutex);
  ReadRecords();
  const auto it = g_records.find({ContentKey(course), no_traffic ? 1u : 0u});
  if (it != g_records.end() && it->second.size() == kRecordBytes) {
    std::memcpy(into, it->second.data(), kRecordBytes);
  }
}

void StoreRecord(int32_t course, bool no_traffic, const CourseRecord& from) {
  if (!InRoutes(course)) {
    return;
  }
  std::lock_guard lock(g_records_mutex);
  ReadRecords();
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&from);
  g_records[{ContentKey(course), no_traffic ? 1u : 0u}].assign(bytes, bytes + kRecordBytes);
  WriteRecords();
  SBX_LOG_INFO("courses: course {}'s record kept in {}", course, launcher::Utf8(RecordsFile()));
}

}  // namespace game::courses
