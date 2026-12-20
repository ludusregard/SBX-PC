// The growable tables' refs (see table_refs.h).

#include "game/table_refs.h"

#include "base/log.h"
#include "game/car_makers.h"
#include "game/car_registry.h"
#include "game/car_models.h"
#include "game/course_tables.h"
#include "game/material_passes.h"
#include "game/model.h"
#include "game/race_camera.h"
#include "game/race_hud.h"
#include "game/scene_models.h"
#include "game/stand_models.h"
#include "game/tuning_screen.h"
#include "system/tables.h"

#include <mutex>
#include <optional>
#include <set>
#include <tuple>

namespace game {

namespace {

std::mutex g_log_mutex;
std::set<std::tuple<const void*, const char*, uint32_t>> g_logged;  // table, file, line

// Once per table and call site.
bool FirstTime(const void* table, const std::source_location& site) {
  std::lock_guard lock(g_log_mutex);
  return g_logged.emplace(table, site.file_name(), site.line()).second;
}

}  // namespace

const TableRows& TableRefBase::Bound() const {
  if (const TableRows* bound = rows_.load(std::memory_order_acquire)) {
    return *bound;
  }
  // Without TABLES.xml's place: the rows written here, read as the original
  // read them (no added rows, and past the rows what follows).
  auto* made = new TableRows{address_, count_, stride_, 0, 0, 0, true};
  const sbx::tables::TablePlace* place = sbx::tables::FindPlace(name_);
  if (place == nullptr || place->stride != stride_) {
    SBX_LOG_WARN("tables: {}: {}; its stock rows at {:08X} ({}) are read", name_,
                 place ? "TABLES.xml's row size isn't the reader's" : "not a growable table in TABLES.xml",
                 address_, count_);
  } else {
    *made = PartRows(place->address, place->count, stride_, place->split, place->extension, place->added,
                     place->fallback, place->fallback_past, part_ == TablePart::kSecond);
  }
  const TableRows* expected = nullptr;
  if (!rows_.compare_exchange_strong(expected, made, std::memory_order_acq_rel)) {
    delete made;
    return *expected;
  }
  return *made;
}

uint32_t TableRefBase::Count() const { return Bound().count + Bound().added; }
uint32_t TableRefBase::StockCount() const { return Bound().count; }
uint32_t TableRefBase::AddedCount() const { return Bound().added; }
uint32_t TableRefBase::StockAddress() const { return Bound().address; }

uint32_t TableRefBase::Address(TableIndex index) const {
  const TableRows& rows = Bound();
  bool in_rows = true;
  // From 1024 on an index is an addon car's (its id or block x the rows a car
  // has + k): the registry's rows, the table's last.
  uint32_t value = index.value;
  if (value >= uint32_t(launcher::cars::kFirstAddonId) && part_ == TablePart::kWhole) {
    if (const std::optional<uint32_t> row = car_registry::AddonRow(name_, value, rows.count, rows.added)) {
      value = *row;
    }
  }
  const uint32_t address = RowAddress(rows, value, in_rows);
  if (!in_rows && FirstTime(this, index.site)) {
    SBX_LOG_WARN("tables: {} has no row {} ({} stock, {} added; {}:{}): {}", name_, index.value, rows.count,
                 rows.added, index.site.file_name(), index.site.line(),
                 rows.fallback_past && index.value < 2 * rows.count ? "what follows the rows is read, as the original"
                                                                     : "its fallback row is read");
  }
  return address;
}

namespace tables {

// The stock rows (the SBX image's), for when TABLES.xml doesn't have them.
const TableRef<TachFaces> kTachFaces{"TachFaces", 0x8200D070, 72};
const TableRef<TachFaces> kSplitTachFaces{"SplitTachFaces", 0x8200F558, 72};
const TableRef<TachFaces> kAltTachFaces{"AltTachFaces", 0x8200FBA0, 72};
const TableRef<TuningLayout> kPageLayouts{"PageLayouts", 0x8200C288, 46};
const TableRef<TuningLayout> kAreaLayouts{"AreaLayouts", 0x8200B648, 184};
const TableRef<InteriorMarks> kInteriorMarks{"InteriorMarks", 0x8200ACE0, 23};
const TableRef<PaintRecord> kPaintRecords{"PaintRecords", 0x82003660, 45};
const TableRef<CockpitPoint> kCockpitPoints{"CockpitPoints", 0x82608D20, 45};
const TableRef<PaintVectors> kPaintVectors{"PaintVectors", 0x825F19B0, 45};
const TableRef<guest::u32_be> kCarModelNameList{"CarModelNameList", 0x825F1878, 45};
const TableRef<GarageCameraPresetList> kGarageCameraPresets{"GarageCameraPresets", 0x82609388, 50};
const TableRef<CarTires> kCarTires{"CarTires", 0x82003ED8, 45};
const TableRef<CarTires> kTrafficTires{"CarTires", 0x82003ED8 + 45 * 24, 16, TablePart::kSecond};
const TableRef<WheelDefaults> kCarWheels{"CarWheels", 0x82004490, 45};
const TableRef<WheelDefaults> kTrafficWheels{"CarWheels", 0x82004490 + 45 * 44, 16, TablePart::kSecond};
const TableRef<BodyKitEntry> kBodyKits{"BodyKits", 0x82009318, 36};
const TableRef<AeroSetEntry> kAeroSets{"AeroSets", 0x82009990, 36};
const TableRef<CarOpenings> kCarOpenings{"CarOpenings", 0x82625DF0, 18};
const TableRef<CarSoundIds> kEngineSoundRecords{"EngineSoundRecords", 0x826062A0, 50};
const TableRef<CourseTableEntry> kCourseTable{"Courses", 0x825F2E40, 24};
const TableRef<CourseRouteEntry> kCourseRoutes{"CourseRoutes", 0, 23};
const TableRef<CourseRouteRule> kCourseRouteRules{"CourseRouteRules", 0, 23};
const TableRef<StartPositionRow> kStartPositions{"StartPositions", 0, 47};
const TableRef<CoursePlaceRow> kCoursePlaces{"CoursePlaces", 0, 8};
const TableRef<CourseSceneryRow> kCourseScenery{"CourseScenery", 0, 23};
const TableRef<SceneryAreaRow> kSceneryAreas{"SceneryAreas", 0, 5};
const TableRef<TrackZoneRangeRow> kTrackZoneRanges{"TrackZoneRanges", 0, 123};
const TableRef<TvZoneForkRow> kTvZoneForks{"TvZoneForks", 0, 55};
const TableRef<FreeRunCameraZoneRow> kFreeRunCameraZones{"FreeRunCameraZones", 0, 8};
const TableRef<ParkingAreaEntryRow> kParkingAreaEntries{"ParkingAreaEntries", 0, 6};

}  // namespace tables

}  // namespace game
