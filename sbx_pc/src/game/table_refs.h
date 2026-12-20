// The growable tables' rows for native readers. A growable table
// (Grow="extend" in TABLES.xml; launcher/table_dump.h, "Growable tables")
// keeps its stock rows where the image has them, untouched; rows mod packages
// add past them are in an extension block in the content arena
// (system/content_arena.h). A TableRef reads both by index: below the stock
// count the stock row, from it on the added row (index - stock count), past
// those the table's fallback row (Fallback, default 0; logged once per call
// site) or, with Fallback="none", what follows the stock rows, as the
// original read it.
//
// With no added rows a stock index reads the same bytes it always did. The
// stock address and count come from TABLES.xml at boot (system/tables.h,
// FindPlace); without it, the ones written here. A Split table (CarTires,
// CarWheels: the model blocks' rows, then the traffic cars') has two refs: the
// first part, which grows, and the second (TablePart::kSecond), which doesn't.
//
// Native code reads these tables only through their refs: no literal address
// inside a growable table's rows outside table_refs.cpp
// (tools/derex/check_constants.py --grow).

#pragma once

#include "game/guest_types.h"
#include "game/table_rows.h"

#include <atomic>
#include <cstdint>
#include <source_location>

namespace game {

struct AeroSetEntry;
struct BodyKitEntry;
struct CarOpenings;
struct CarSoundIds;
struct CarTires;
struct CockpitPoint;
struct CoursePlaceRow;
struct CourseRouteEntry;
struct CourseRouteRule;
struct CourseSceneryRow;
struct FreeRunCameraZoneRow;
struct ParkingAreaEntryRow;
struct SceneryAreaRow;
struct TrackZoneRangeRow;
struct TvZoneForkRow;
struct CourseTableEntry;
struct GarageCameraPresetList;
struct InteriorMarks;
struct PaintRecord;
struct PaintVectors;
struct StartPositionRow;
struct TachFaces;
struct TuningLayout;
struct WheelDefaults;

enum class TablePart : uint8_t {
  kWhole,   // every row; a Split table's first part (and its added rows)
  kSecond,  // a Split table's second part: its row 0 is the table's Split row
};

// A row index, with where it's read for the out-of-range log.
struct TableIndex {
  template <typename T>
  TableIndex(T index, std::source_location where = std::source_location::current())
      : value(uint32_t(index)), site(where) {}
  uint32_t value;
  std::source_location site;
};

class TableRefBase {
 public:
  // `name` as in TABLES.xml.
  constexpr TableRefBase(const char* name, uint32_t stride, uint32_t address, uint32_t count, TablePart part)
      : name_(name), stride_(stride), address_(address), count_(count), part_(part) {}

  const char* name() const { return name_; }
  // The rows an index reaches: the stock rows and the added ones.
  uint32_t Count() const;
  uint32_t StockCount() const;
  uint32_t AddedCount() const;
  // Where the stock rows are (the image).
  uint32_t StockAddress() const;
  // The guest address of the row (see above for an index past the rows).
  uint32_t Address(TableIndex index) const;

 private:
  const TableRows& Bound() const;

  const char* name_;
  uint32_t stride_;
  uint32_t address_;
  uint32_t count_;
  TablePart part_;
  mutable std::atomic<const TableRows*> rows_{nullptr};
};

template <typename Row>
class TableRef : public TableRefBase {
 public:
  // `address` and `count`: the part's stock rows, for when TABLES.xml doesn't
  // have the table.
  constexpr TableRef(const char* name, uint32_t address, uint32_t count, TablePart part = TablePart::kWhole)
      : TableRefBase(name, uint32_t(sizeof(Row)), address, count, part) {}

  const Row& operator[](TableIndex index) const { return *guest::At<Row>(Address(index)); }
  // For the writable tables the game changes in place.
  Row* Mutable(TableIndex index) const { return guest::At<Row>(Address(index)); }
};

namespace tables {

// By car id.
extern const TableRef<TachFaces> kTachFaces;
extern const TableRef<TachFaces> kSplitTachFaces;
extern const TableRef<TachFaces> kAltTachFaces;
extern const TableRef<TuningLayout> kPageLayouts;   // car id x 2 + editor
extern const TableRef<TuningLayout> kAreaLayouts;   // car id x 8 + area
extern const TableRef<InteriorMarks> kInteriorMarks;

// By model block.
extern const TableRef<PaintRecord> kPaintRecords;
extern const TableRef<CockpitPoint> kCockpitPoints;
extern const TableRef<PaintVectors> kPaintVectors;
extern const TableRef<guest::u32_be> kCarModelNameList;  // the address of the block's name
extern const TableRef<GarageCameraPresetList> kGarageCameraPresets;
extern const TableRef<CarTires> kCarTires;
extern const TableRef<CarTires> kTrafficTires;        // CarTires' second part, by traffic car
extern const TableRef<WheelDefaults> kCarWheels;
extern const TableRef<WheelDefaults> kTrafficWheels;  // CarWheels' second part, by traffic car
extern const TableRef<BodyKitEntry> kBodyKits;        // block x 2 + kit - 1
extern const TableRef<AeroSetEntry> kAeroSets;        // block x 2 + set
extern const TableRef<CarOpenings> kCarOpenings;
extern const TableRef<CarSoundIds> kEngineSoundRecords;  // by sound block (traffic: 47)

// Courses (game/course_tables.h reads them; the others go through it).
extern const TableRef<CourseTableEntry> kCourseTable;  // by course index (place x 3 + variant)
// SBX's own (Source="engine"): no image rows, so no stock address here.
extern const TableRef<CourseRouteEntry> kCourseRoutes;    // by course number
extern const TableRef<CourseRouteRule> kCourseRouteRules;  // by course number
extern const TableRef<StartPositionRow> kStartPositions;  // by route number
extern const TableRef<CoursePlaceRow> kCoursePlaces;      // by place
extern const TableRef<CourseSceneryRow> kCourseScenery;   // by course number
extern const TableRef<SceneryAreaRow> kSceneryAreas;      // (place, area) rows
extern const TableRef<TrackZoneRangeRow> kTrackZoneRanges;  // in each zone's order
extern const TableRef<TvZoneForkRow> kTvZoneForks;        // in each zone's order
extern const TableRef<FreeRunCameraZoneRow> kFreeRunCameraZones;  // by zone (8)
extern const TableRef<ParkingAreaEntryRow> kParkingAreaEntries;   // by parking area (6)

}  // namespace tables

}  // namespace game
