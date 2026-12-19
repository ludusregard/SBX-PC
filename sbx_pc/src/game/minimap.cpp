// The minimap's helpers (--native_race_hud): the racers' lookups it uses,
// the course set's points, the marker list (80 matrices on a fixed list),
// the markers' draws, the marker triangle's set-up and records, the
// primitives' transform and the scaling matrix, and the minimap's draw
// (wrapped by subtick, which puts its blink clock back on render-only passes).

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/course_options.h"
#include "game/course_scenery.h"
#include "game/data_tables.h"
#include "game/fixed_list.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_setup.h"
#include "game/render_services.h"
#include "game/save_data.h"
#include "game/track_route.h"

#include <algorithm>
#include <iterator>
#include "game/vehicle.h"
#include "hooks/native_calls.h"

SBX_SETTING_DECLARE(bool, native_race_hud);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;

// The minimap's marker list: 80 matrices on a fixed list (the list's words,
// then 4 bytes, then the items).
struct MarkerList {
  using Links = FixedList<80, uint8_t>;  // Its nodes and heads; the items aren't these.

  Links::Node nodes[80];
  i16_be free_head;
  i16_be unknown_free;
  i16_be head;
  i16_be unknown_head;
  i16_be count;
  i16_be unknown_count;
  uint8_t unknown_332[4];
  Matrix items[80];

  Links* links() { return reinterpret_cast<Links*>(this); }
};
GUEST_OFFSET(MarkerList, free_head, 320);
GUEST_OFFSET(MarkerList, head, 324);
GUEST_OFFSET(MarkerList, count, 328);
GUEST_OFFSET(MarkerList, items, 336);
GUEST_SIZE(MarkerList, 5456);

// A minimap triangle (Triangle::Init): a matrix, its kind, three vertices.
struct MapTriangle {
  enum Kind : uint32_t {
    kFlat = 0,     // Filled (Triangle::RecordFlat).
    kOutline = 1,  // Its outline.
  };

  // A vertex's color: one word a channel, its low byte read.
  struct Color {
    u32_be red, green, blue, alpha;
  };

  Matrix matrix;
  u32_be kind;
  u32_be unknown_68;
  u32_be unknown_72;
  uint8_t unknown_76[4];
  Vector vertices[3];
  Color colors[3];
};
GUEST_OFFSET(MapTriangle, kind, 64);
GUEST_OFFSET(MapTriangle, vertices, 80);
GUEST_OFFSET(MapTriangle, colors, 128);
GUEST_SIZE(MapTriangle, 176);

// The primitives' render queue and command list (both guest objects).
struct PrimitiveLists {
  u32_be render_queue;
  u32_be command_list;
};
constexpr uint32_t kPrimitiveLists = 0x826C7E78;

// The course set's point table (SetList, at the course set's +3180): +528 a
// pointer per entry to 4 x 4 points.
struct SetList {
  uint8_t unknown_0[528];
  u32_be entries[1];
};
GUEST_OFFSET(SetList, entries, 528);

// An item's save record and its data-table record (sub_820F2988's answer).
struct ItemResultRef {
  i32_be id;
  ptr<ItemResult> result;
  ptr<ItemRecord> item;
};
GUEST_SIZE(ItemResultRef, 12);

// The minimap's marker types (Minimap::RacerMarkerType).
enum MarkerType : int32_t {
  kNoMarker = -1,
  kMarkerStage = 1,     // A stage racer or one without an item.
  kMarkerNoRaces = 2,   // Races, wins and +4 add up to 0 or less.
  kMarkerUnbeaten = 3,  // Never beaten (or a rival in its chain).
  kMarkerBeaten = 4,
};

constexpr uint32_t kRaceRacersPointer = kRaceRacers;
constexpr float kOne = 1.0f;   // 0x82000A20
constexpr float kZero = 0.0f;  // 0x82000A24

}  // namespace

// Race::RacerVehicle (sub_8216E420): the vehicle of a racer slot, 0 without
// the racers' manager.
Vehicle* RaceRacerVehicle(uint32_t number) {
  RaceRacers* racers = At<RaceRacers>(*At<u32_be>(kRaceRacersPointer));
  if (racers == nullptr) {
    return nullptr;
  }
  const uint32_t racer = *Element<u32_be>(AddressOf(racers->racers), number);
  // A missing racer reads address 0 as the original does.
  return VehicleGet(reinterpret_cast<RaceRacer*>(guest::Host(racer))->vehicle);
}

// Race::FindPlayerEntry (sub_8216E4B0): the first entry of the first player
// (`first`) or the second, else none.
RaceRacer* RaceFindPlayerEntry(RaceRacers* racers, bool first) {
  const uint32_t flag = first ? RaceRacer::kHuman : RaceRacer::kSecondHuman;
  for (int32_t i = 0; i < racers->entry_count; i++) {
    RaceRacer* entry = Element<RaceRacer>(AddressOf(racers->entries), uint32_t(i));
    if ((entry->flags & flag) != 0) {
      return entry;
    }
  }
  return nullptr;
}

// SetList::Point (sub_821465A8): a point of an entry's 4 x 4, w 1.0.
void SetListPoint(const SetList* list, Vector* out, int32_t entry, int32_t row, int32_t column) {
  const uint32_t points = *Element<u32_be>(AddressOf(list->entries), uint32_t(entry));
  const Vector* point = Element<Vector>(points, uint32_t(4 * row + column));
  Vector result;
  result.x = point->x;
  result.y = point->y;
  result.z = point->z;
  result.w = kOne;
  *out = result;
}

namespace {

// ItemResults::Ref (sub_820F2988, shared, recompiled): the item's records,
// into a record on the caller's guest frame (at the original's place).
ItemResultRef ItemResultRefOf(Guest& g, uint32_t out, int32_t id) {
  g.Call(sub_820F2988, out, SaveDataOf(0), id);
  return *At<ItemResultRef>(out);
}

}  // namespace

// sub_820F2B90: down an item's chain of first rivals (race kind 3): unbeaten
// for the first never beaten, none at the chain's end.
int32_t MinimapRivalMarkerType(Guest& g, const ItemRecord* item) {
  const int32_t rival = item->rivals[0];
  if (rival == -1) {
    return kNoMarker;
  }
  guest::StackFrame frame(g.ctx, 112);
  const ItemResultRef ref = ItemResultRefOf(g, frame.Local(80), rival);
  if (uint16_t(ref.result->wins) == 0) {
    return kMarkerUnbeaten;
  }
  return MinimapRivalMarkerType(g, ref.item.get());
}

namespace {

// Which branch numbers a player's branch shows on the minimap besides its
// own (the switch at 0x82006778).
bool BranchShown(uint32_t player_branch, uint32_t branch) {
  switch (player_branch) {
    case 1: return branch == 1 || branch == 5;
    case 2: return branch == 2 || branch == 6;
    case 3: return branch == 3 || branch == 6;
    case 4: return branch == 4 || branch == 5;
    case 5: return branch == 1 || branch == 4 || branch == 5;
    case 6: return branch == 2 || branch == 3 || branch == 6;
    case 7: return branch == 7 || branch == 14;
    case 8: return branch == 8 || branch == 13;
    case 13: return branch == 3 || branch == 8 || branch == 13;
    case 14: return branch == 4 || branch == 7 || branch == 14;
    default: return branch == player_branch;
  }
}

}  // namespace

// Minimap::RacerMarkerType (sub_820F2C00): a racer entry's marker type, or
// none when it's off the route or on a branch the player's doesn't show.
int32_t MinimapRacerMarkerType(Guest& g, const RaceRacer* entry, uint32_t player_branch) {
  int32_t type = kNoMarker;
  const RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  int32_t id = -1;
  if ((entry->flags & RaceRacer::kStage) == 0) {
    const uint32_t record = uint32_t(int32_t(entry->record));
    id = Element<RacerRecord>(AddressOf(race->racers.records), record)->unknown_3912;
  }
  if (id == -1) {
    type = kMarkerStage;
  } else {
    guest::StackFrame frame(g.ctx, 144);
    const ItemResultRef ref = ItemResultRefOf(g, frame.Local(80), id);
    const ItemResult* result = ref.result.get();
    if (uint16_t(result->wins) != 0) {
      type = kMarkerBeaten;
      if (uint16_t(ref.item->race_kind) == 3) {
        const int32_t rival = MinimapRivalMarkerType(g, ref.item.get());
        if (rival != kNoMarker) {
          type = rival;
        }
      }
    }
    const int16_t wins = result->wins;
    if (wins == 0) {
      type = kMarkerUnbeaten;
    }
    const int16_t total = int16_t(result->unknown_4 + int16_t(uint16_t(result->unknown_0)) + wins);
    if (total <= 0) {
      type = kMarkerNoRaces;
    }
  }
  const track_route::Place place = entry->place;
  if (place.section <= -1 || place.slice <= -1) {
    return kNoMarker;
  }
  if (type == kMarkerStage) {
    return type;
  }
  const uint32_t branch =
      At<track_route::Route>(track_route::kRoute)->SectionAt(uint16_t(place.section))->branch;
  return BranchShown(player_branch, branch) ? type : kNoMarker;
}

// List80::Insert (sub_820F5108): a matrix linked in at a position.
void MarkerListInsert(Guest& g, MarkerList* list, const Matrix* matrix, uint32_t position) {
  list->links()->Link(int16_t(position));
  const int32_t slot = list->links()->Walk(position)->slot;
  g.Call(sub_820A0E18, Element<Matrix>(AddressOf(list->items), uint32_t(slot)), matrix);  // Matrix::Copy
}

// List80::Copy (sub_820F5078): the matrix at a position copied out.
void MarkerListCopy(Guest& g, Matrix* out, MarkerList* list, uint32_t position) {
  const int32_t slot = list->links()->Walk(position)->slot;
  out->right.w = kOne;
  out->up.w = kOne;
  out->forward.w = kOne;
  out->position.w = kOne;
  g.Call(sub_8258CB90, out, Element<Matrix>(AddressOf(list->items), uint32_t(slot)), 64u);  // memcpy
}

// Triangle::Init (sub_820F3F10): an identity matrix, kind flat, three
// vertices with w 1.0.
void MapTriangleInit(MapTriangle* triangle) {
  triangle->matrix = Identity();
  triangle->kind = MapTriangle::kFlat;
  triangle->unknown_68 = 0;
  triangle->unknown_72 = 2;
  for (Vector& vertex : triangle->vertices) {
    vertex.w = kOne;
  }
}

namespace {

uint32_t CommandList() { return At<PrimitiveLists>(kPrimitiveLists)->command_list; }

// CommandList::AllocateSlots (sub_82572638, recompiled): one slot.
Command* NextSlot(Guest& g) { return At<Command>(g.Call(sub_82572638, CommandList(), 1u)); }

}  // namespace

// Primitive::RecordTransform (sub_82178EF8): the primitive's matrix times
// the pass's view-projection (on the original's frame), then a command 7
// (probably vertex constants c0 to c3) and the product's four rows. The
// rows' w 1.0 stores before the multiply are overwritten by it. Returns the
// last slot.
uint32_t PrimitiveRecordTransform(Guest& g, CameraPass* pass, Matrix* world) {
  guest::StackFrame frame(g.ctx, 160);
  Matrix* product = At<Matrix>(frame.Local(80));
  product->right.w = kOne;
  product->up.w = kOne;
  product->forward.w = kOne;
  product->position.w = kOne;
  g.Call(sub_8209BE70, product, world, &pass->view_projection);  // Matrix::Multiply
  Command* slot = NextSlot(g);
  slot->count = 0;
  slot->command = 7;
  slot->argument = 1;
  slot->unknown_12[0] = 0;
  slot->unknown_12[1] = 4;
  uint32_t row = 0;
  for (const Vector& source : {product->right, product->up, product->forward, product->position}) {
    row = g.Call(sub_82572638, CommandList(), 1u);  // CommandList::AllocateSlots
    *At<Vector>(row) = source;
  }
  return row;
}

namespace {

// A triangle vertex's color as ARGB from its channels' low bytes.
uint32_t VertexColor(const MapTriangle::Color& color) {
  return uint32_t(color.alpha) << 24 | (uint32_t(color.red) & 0xFF) << 16 |
         (uint32_t(color.green) & 0xFF) << 8 | (uint32_t(color.blue) & 0xFF);
}

}  // namespace

// Triangle::RecordFlat (sub_8217A288, kind 0: a filled triangle) and
// sub_8217A3D8 (kind 1: its outline, vertices 0, 1, 2, 0): a chunk with the
// transform, a command 13, the vertices and a command 15, queued with the
// sort key at depth 0. r3 as the render queue's submit leaves it.
void MapTriangleRecord(Guest& g, MapTriangle* triangle, CameraPass* pass, uint64_t key,
                           bool outline) {
  guest::StackFrame frame(g.ctx, 128);
  g.Call(sub_82572568, CommandList());  // CommandList::OpenChunk
  CommandChunkHeader* header = At<CommandChunkHeader>(g.Call(sub_82572638, CommandList(), 1u));
  PrimitiveRecordTransform(g, pass, &triangle->matrix);
  Command* draw = NextSlot(g);
  draw->command = 13;
  draw->count = outline ? 3 : 4;  // The primitive type.
  draw->argument = 0;
  std::fill(std::begin(draw->unknown_12), std::end(draw->unknown_12), uint8_t(0));
  const uint32_t count = outline ? 4 : 3;
  const uint32_t vertices = g.Call(sub_825726A0, CommandList(), count, 1u);  // AllocateVertices
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t from = i % 3;
    PrimitiveVertex* vertex = Element<PrimitiveVertex>(vertices, i);
    vertex->x = triangle->vertices[from].x;
    vertex->y = triangle->vertices[from].y;
    vertex->z = triangle->vertices[from].z;
    vertex->color = VertexColor(triangle->colors[from]);
  }
  NextSlot(g)->command = 15;
  g.Call(sub_825725E8, CommandList());                              // CommandList::CloseChunk
  const uint32_t slots = g.Call(sub_82572620, CommandList());  // CommandList::ChunkSlots
  header->unknown_0 = 0;
  header->kind = 0;
  header->link = 0;
  header->unknown_12 = 0;
  header->count = slots - 1;
  void* queue = At<u32_be>(At<PrimitiveLists>(kPrimitiveLists)->render_queue);
  g.ctx.f1.f64 = double(kZero);
  g.CallVirtual(queue, RenderQueueSlots::kSubmit, header, key);
}

// Triangle::Record (sub_8217B988): by its kind, filled or its outline;
// other kinds record nothing (r3 left as it was).
void MapTriangleRecordByKind(Guest& g, MapTriangle* triangle, CameraPass* pass, uint64_t key) {
  if (triangle->kind <= MapTriangle::kOutline) {
    MapTriangleRecord(g, triangle, pass, key, triangle->kind == MapTriangle::kOutline);
  }
}

namespace {

// The markers' shapes: triangles of three (x, 0, z, 1) vertices, made in
// guest memory once (a guard bit, then the words in order, then their
// clean-up to atexit) from the image's floats. The first triangles take the
// marker's color, the rest are black (its outline).
struct MarkerShape {
  uint32_t guard;     // Bit 0 once made.
  uint32_t table;     // Triangles of 3 vectors.
  uint32_t cleanup;   // Handed to atexit.
  const float* words;
  uint32_t triangles;
  uint32_t colored;
  uint32_t frame;     // The draw's frame size (the triangle at +80).
};

// Minimap::DrawCarMarker's: an arrow along +z and its outline.
constexpr float kCarMarkerWords[] = {
    1.91756f, 0.0f, -2.1567f, 1.0f, -1.91756f, 0.0f, -2.1567f, 1.0f, 0.0f, 0.0f, 4.3134f, 1.0f,
    1.91756f, 0.0f, -2.1567f, 1.0f, -1.91756f, 0.0f, -2.1567f, 1.0f, -2.58724f, 0.0f, -2.6567f, 1.0f,
    -2.58724f, 0.0f, -2.6567f, 1.0f, 2.58724f, 0.0f, -2.6567f, 1.0f, 1.91756f, 0.0f, -2.1567f, 1.0f,
    -1.91756f, 0.0f, -2.1567f, 1.0f, 0.0f, 0.0f, 4.3134f, 1.0f, 0.0f, 0.0f, 6.073f, 1.0f,
    0.0f, 0.0f, 6.073f, 1.0f, -2.58724f, 0.0f, -2.6567f, 1.0f, -1.91756f, 0.0f, -2.1567f, 1.0f,
    0.0f, 0.0f, 4.3134f, 1.0f, 1.91756f, 0.0f, -2.1567f, 1.0f, 2.58724f, 0.0f, -2.6567f, 1.0f,
    2.58724f, 0.0f, -2.6567f, 1.0f, 0.0f, 0.0f, 6.073f, 1.0f, 0.0f, 0.0f, 4.3134f, 1.0f,
};
// Minimap::DrawPointMarker's: an octagon-like point and its outline.
constexpr float kPointMarkerWords[] = {
    -1.16673f, 0.0f, 1.16673f, 1.0f, -1.65f, 0.0f, 0.0f, 1.0f, -1.16673f, 0.0f, -1.16673f, 1.0f,
    -1.16673f, 0.0f, -1.16673f, 1.0f, 0.0f, 0.0f, -1.65f, 1.0f, -1.16673f, 0.0f, 1.16673f, 1.0f,
    1.65f, 0.0f, 0.0f, 1.0f, 1.16673f, 0.0f, 1.16673f, 1.0f, 0.0f, 0.0f, 1.65f, 1.0f,
    0.0f, 0.0f, 1.65f, 1.0f, 1.16673f, 0.0f, -1.16673f, 1.0f, 1.65f, 0.0f, 0.0f, 1.0f,
    0.0f, 0.0f, 1.65f, 1.0f, -1.16673f, 0.0f, 1.16673f, 1.0f, 0.0f, 0.0f, -1.65f, 1.0f,
    0.0f, 0.0f, -1.65f, 1.0f, 1.16673f, 0.0f, -1.16673f, 1.0f, 0.0f, 0.0f, 1.65f, 1.0f,
    2.1912f, 0.0f, 0.0f, 1.0f, 1.54941f, 0.0f, 1.154941f, 1.0f, 1.16673f, 0.0f, 1.16673f, 1.0f,
    1.16673f, 0.0f, 1.16673f, 1.0f, 1.65f, 0.0f, 0.0f, 1.0f, 2.1912f, 0.0f, 0.0f, 1.0f,
    1.54941f, 0.0f, 1.154941f, 1.0f, 0.0f, 0.0f, 2.1912f, 1.0f, 0.0f, 0.0f, 1.65f, 1.0f,
    0.0f, 0.0f, 1.65f, 1.0f, 1.16673f, 0.0f, 1.16673f, 1.0f, 1.54941f, 0.0f, 1.154941f, 1.0f,
    0.0f, 0.0f, 2.1912f, 1.0f, -1.54941f, 0.0f, 1.154941f, 1.0f, -1.16673f, 0.0f, 1.16673f, 1.0f,
    -1.16673f, 0.0f, 1.16673f, 1.0f, 0.0f, 0.0f, 1.65f, 1.0f, 0.0f, 0.0f, 2.1912f, 1.0f,
    -1.54941f, 0.0f, 1.154941f, 1.0f, -2.1612f, 0.0f, 0.0f, 1.0f, -1.65f, 0.0f, 0.0f, 1.0f,
    -1.65f, 0.0f, 0.0f, 1.0f, -1.16673f, 0.0f, 1.16673f, 1.0f, -1.54941f, 0.0f, 1.154941f, 1.0f,
    -2.1612f, 0.0f, 0.0f, 1.0f, -1.54941f, 0.0f, -1.154941f, 1.0f, -1.16673f, 0.0f, -1.16673f, 1.0f,
    -1.16673f, 0.0f, -1.16673f, 1.0f, -1.65f, 0.0f, 0.0f, 1.0f, -2.1612f, 0.0f, 0.0f, 1.0f,
    -1.54941f, 0.0f, -1.154941f, 1.0f, 0.0f, 0.0f, -2.1912f, 1.0f, 0.0f, 0.0f, -1.65f, 1.0f,
    0.0f, 0.0f, -1.65f, 1.0f, -1.16673f, 0.0f, -1.16673f, 1.0f, -1.54941f, 0.0f, -1.154941f, 1.0f,
    0.0f, 0.0f, -2.1912f, 1.0f, 1.54941f, 0.0f, -1.154941f, 1.0f, 1.16673f, 0.0f, -1.16673f, 1.0f,
    1.16673f, 0.0f, -1.16673f, 1.0f, 0.0f, 0.0f, -1.65f, 1.0f, 0.0f, 0.0f, -2.1912f, 1.0f,
    1.54941f, 0.0f, -1.154941f, 1.0f, 2.1912f, 0.0f, 0.0f, 1.0f, 1.65f, 0.0f, 0.0f, 1.0f,
    1.65f, 0.0f, 0.0f, 1.0f, 1.16673f, 0.0f, -1.16673f, 1.0f, 1.54941f, 0.0f, -1.154941f, 1.0f,
};
constexpr MarkerShape kCarMarker = {0x826B5350, 0x826B5200, 0x825C0298, kCarMarkerWords, 7, 1, 320};
constexpr MarkerShape kPointMarker = {0x826B5780, 0x826B5360, 0x825C02A0, kPointMarkerWords, 22, 6,
                                      336};
static_assert(sizeof(kCarMarkerWords) == 7 * sizeof(Vector) * 3);
static_assert(sizeof(kPointMarkerWords) == 22 * sizeof(Vector) * 3);

}  // namespace

// Minimap::DrawCarMarker (sub_820F4758) and Minimap::DrawPointMarker
// (sub_820F4A78): the shape made once, then each triangle set up on the
// draw's frame, its vertices from the shape, its colors, the marker's matrix
// copied in (memcpy) and recorded with sort key 104.
void MinimapDrawMarker(Guest& g, const MarkerShape& shape, CameraPass* pass,
                       const MapTriangle::Color* color, const Matrix* matrix) {
  guest::StackFrame frame(g.ctx, shape.frame);
  u32_be* guard = At<u32_be>(shape.guard);
  if ((*guard & 1) == 0) {
    *guard = *guard | 1;
    for (uint32_t i = 0; i < shape.triangles * 12; i++) {
      *Element<f32_be>(shape.table, i) = shape.words[i];
    }
    g.Call(sub_8258C7E8, shape.cleanup);  // atexit
  }
  MapTriangle* triangle = At<MapTriangle>(frame.Local(80));
  const MapTriangle::Color black = {0, 0, 0, 255};
  for (uint32_t i = 0; i < shape.triangles; i++) {
    MapTriangleInit(triangle);
    const Vector* vertices = Element<Vector>(shape.table, 3 * i);
    for (uint32_t v = 0; v < 3; v++) {
      triangle->vertices[v] = vertices[v];
    }
    const MapTriangle::Color fill = i < shape.colored ? *color : black;
    for (MapTriangle::Color& vertex_color : triangle->colors) {
      vertex_color = fill;
    }
    g.Call(sub_8258CB90, triangle, matrix, 64u);  // memcpy
    MapTriangleRecordByKind(g, triangle, pass, 104);
  }
}

// Minimap::Scaling (sub_820F2DC8): a scaling matrix. The identity is copied
// in from the guest stack with memcpy, as the original does.
void MinimapScaling(Guest& g, Matrix* out, const Vector* scale) {
  guest::StackFrame frame(g.ctx, 176);
  Matrix* identity = At<Matrix>(frame.Local(80));
  *identity = Identity();
  g.Call(sub_8258CB90, out, identity, 64u);  // memcpy
  out->right.x = scale->x;
  out->up.y = scale->y;
  out->forward.z = scale->z;
}

}  // namespace game

using namespace game;

#define SBX_MINIMAP_FALLBACK(name)    \
  REX_FUNC_PROLOGUE();                \
  if (!SBX_GET(native_race_hud)) {    \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// sub_820F2B90: r3 the item.
extern "C" REX_FUNC(sub_820F2B90) {
  SBX_MINIMAP_FALLBACK(sub_820F2B90)
  ctx.r3.s64 = MinimapRivalMarkerType(g, At<ItemRecord>(ctx.r3.u32));
}

// Minimap::RacerMarkerType: r3 the racer entry, r4 the player's branch number.
extern "C" REX_FUNC(sub_820F2C00) {
  SBX_MINIMAP_FALLBACK(sub_820F2C00)
  ctx.r3.s64 = MinimapRacerMarkerType(g, At<RaceRacer>(ctx.r3.u32), ctx.r4.u32);
}

// Race::RacerVehicle: r3 the racer slot.
extern "C" REX_FUNC(sub_8216E420) {
  SBX_MINIMAP_FALLBACK(sub_8216E420)
  ctx.r3.u64 = AddressOf(RaceRacerVehicle(ctx.r3.u32));
}

// Race::FindPlayerEntry: r3 the racers' manager, r4 nonzero for the first player.
extern "C" REX_FUNC(sub_8216E4B0) {
  SBX_MINIMAP_FALLBACK(sub_8216E4B0)
  ctx.r3.u64 = AddressOf(RaceFindPlayerEntry(At<RaceRacers>(ctx.r3.u32), ctx.r4.u32 != 0));
}

// SetList::Point: r3 the list, r4 out, r5 the entry, r6 the row, r7 the column.
extern "C" REX_FUNC(sub_821465A8) {
  SBX_MINIMAP_FALLBACK(sub_821465A8)
  SetListPoint(At<SetList>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.r5.s32, ctx.r6.s32,
               ctx.r7.s32);
}

// List80::Link: r3 the list, r4 the position.
extern "C" REX_FUNC(sub_820F3F90) {
  SBX_MINIMAP_FALLBACK(sub_820F3F90)
  At<MarkerList>(ctx.r3.u32)->links()->Link(int16_t(ctx.r4.u32));
}

// List80::Insert: r3 the list, r4 the matrix, r5 the position.
extern "C" REX_FUNC(sub_820F5108) {
  SBX_MINIMAP_FALLBACK(sub_820F5108)
  MarkerListInsert(g, At<MarkerList>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), ctx.r5.u32);
}

// List80::Copy: r3 out (returned), r4 the list, r5 the position.
extern "C" REX_FUNC(sub_820F5078) {
  SBX_MINIMAP_FALLBACK(sub_820F5078)
  const uint32_t out = ctx.r3.u32;
  MarkerListCopy(g, At<Matrix>(out), At<MarkerList>(ctx.r4.u32), ctx.r5.u32);
  ctx.r3.u64 = out;
}

// Triangle::Init: r3 the triangle.
extern "C" REX_FUNC(sub_820F3F10) {
  SBX_MINIMAP_FALLBACK(sub_820F3F10)
  MapTriangleInit(At<MapTriangle>(ctx.r3.u32));
}

// Minimap::Scaling: r3 out, r4 the scale.
extern "C" REX_FUNC(sub_820F2DC8) {
  SBX_MINIMAP_FALLBACK(sub_820F2DC8)
  MinimapScaling(g, At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Primitive::RecordTransform: r3 the camera pass, r4 the primitive (its
// matrix first). Returns the last slot.
extern "C" REX_FUNC(sub_82178EF8) {
  SBX_MINIMAP_FALLBACK(sub_82178EF8)
  ctx.r3.u64 = PrimitiveRecordTransform(g, At<CameraPass>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Triangle::RecordFlat: r3 the triangle, r4 the camera pass, r5 the sort key.
extern "C" REX_FUNC(sub_8217A288) {
  SBX_MINIMAP_FALLBACK(sub_8217A288)
  MapTriangleRecord(g, At<MapTriangle>(ctx.r3.u32), At<CameraPass>(ctx.r4.u32), ctx.r5.u64, false);
}

// The kind 1 record (its outline): as Triangle::RecordFlat.
extern "C" REX_FUNC(sub_8217A3D8) {
  SBX_MINIMAP_FALLBACK(sub_8217A3D8)
  MapTriangleRecord(g, At<MapTriangle>(ctx.r3.u32), At<CameraPass>(ctx.r4.u32), ctx.r5.u64, true);
}

// Triangle::Record: r3 the triangle, r4 the camera pass, r5 the sort key.
extern "C" REX_FUNC(sub_8217B988) {
  SBX_MINIMAP_FALLBACK(sub_8217B988)
  MapTriangleRecordByKind(g, At<MapTriangle>(ctx.r3.u32), At<CameraPass>(ctx.r4.u32), ctx.r5.u64);
}

// Minimap::DrawCarMarker: r3 the camera pass, r4 the color, r5 the matrix.
extern "C" REX_FUNC(sub_820F4758) {
  SBX_MINIMAP_FALLBACK(sub_820F4758)
  MinimapDrawMarker(g, kCarMarker, At<CameraPass>(ctx.r3.u32), At<MapTriangle::Color>(ctx.r4.u32),
                    At<Matrix>(ctx.r5.u32));
}

// Minimap::DrawPointMarker: as DrawCarMarker.
extern "C" REX_FUNC(sub_820F4A78) {
  SBX_MINIMAP_FALLBACK(sub_820F4A78)
  MinimapDrawMarker(g, kPointMarker, At<CameraPass>(ctx.r3.u32), At<MapTriangle::Color>(ctx.r4.u32),
                    At<Matrix>(ctx.r5.u32));
}

// --- Minimap::Draw (wrapped: src/subtick/per_frame_logic.cpp) ---

namespace game {
namespace {

// The racers' markers sorted into five groups by color, on the draw's frame:
// the marker type the group's color is for (-1 while empty), its color and
// its matrices.
struct MarkerGroup {
  i32_be type;
  uint8_t unknown_4[12];  // Never written.
  MapTriangle::Color color;
  MarkerList list;
};
GUEST_OFFSET(MarkerGroup, color, 16);
GUEST_OFFSET(MarkerGroup, list, 32);
GUEST_SIZE(MarkerGroup, 5488);

// The draw's frame (the original's, 28,336 bytes): what's handed to callees
// by address sits at the original's offsets.
namespace minimap_frame {
constexpr uint32_t kSize = 28336;
constexpr uint32_t kRouteOrigin = 80;   // A racer's route point (x, 0, z, 1).
constexpr uint32_t kSecondColor = 80;   // The points' row 3 color, then copied to kColor.
constexpr uint32_t kMarker = 96;        // A racer's marker matrix.
constexpr uint32_t kPoint = 160;
constexpr uint32_t kColor = 192;        // The points' marker color.
constexpr uint32_t kRouteScale = 208;
constexpr uint32_t kPointScale = 224;
constexpr uint32_t kSecondScale = 240;
constexpr uint32_t kRange = 256;        // The course models' DrawRange.
constexpr uint32_t kCarScale = 272;
constexpr uint32_t kPointMatrix = 288;
constexpr uint32_t kWorld = 352;        // The course models' (identity).
constexpr uint32_t kViewProjection = 416;
constexpr uint32_t kTurn = 480;         // Also the stage StagesCopy fills.
constexpr uint32_t kCarMatrix = 560;
constexpr uint32_t kCopied = 624;       // A marker matrix copied out of its group.
constexpr uint32_t kGroups = 688;
}  // namespace minimap_frame

constexpr int kMarkerGroups = 5;
constexpr int kMarkerColors = 5;
constexpr float kMapScale = 100.0f;                 // 0x82002A10
constexpr float kQuarterTurn = 1.57079637f;         // 0x82001F8C
constexpr float kPointFloor = -1000.0f;             // 0x820067E0
constexpr float kCourseNear = 10000.0f;             // 0x820027CC
constexpr float kCourseFar = 50000.0f;              // 0x820067DC
constexpr uint32_t kDrawKey = 0x8296DD6C;           // The draws' render queue keys.
constexpr uint32_t kDrawKey2 = 0x8296DD60;
constexpr uint32_t kSceneView = 0x8264EA00;         // A Matrix: the pass's view.
constexpr uint32_t kMarkerColors_ = 0x826B5790;     // Five MapTriangle::Colors.
constexpr uint32_t kMarkerColorsGuard = 0x826B57E0;
constexpr uint32_t kMarkerColorsCleanUp = 0x825C0290;
constexpr uint32_t kBlinkFrames = 0x826B5784;
constexpr uint32_t kBlinkPhase = 0x826B5788;
constexpr uint32_t kLinkMode = 0x826B72E0;          // +4: 1 on a system link's host.

Matrix* FrameMatrix(const guest::StackFrame& frame, uint32_t offset) {
  return At<Matrix>(frame.Local(offset));
}
Vector* FrameVector(const guest::StackFrame& frame, uint32_t offset) {
  return At<Vector>(frame.Local(offset));
}

// The map's x and z scaling (100, 1, 100, 1) at `offset`, made into a
// scaling matrix at `out`. On a course whose map is drawn larger, the markers
// stay the size they are.
void MapScaling(Guest& g, const guest::StackFrame& frame, uint32_t scale_at, Matrix* out) {
  Vector* scale = FrameVector(frame, scale_at);
  const float size = kMapScale / CourseMapZoom();
  *scale = Vector{size, 1.0f, size, 1.0f};
  MinimapScaling(g, out, scale);
}

// The course set's models, seen from above: every shape of the models in
// its second list (all of them, or in a race 1 to 4 of them by the race's
// course flags), each model's texture provider cleared first.
void MinimapDrawCourse(Guest& g, const guest::StackFrame& frame, CourseSet* set,
                       SceneryDrawPass* draw_pass, CameraPass* pass) {
  namespace f = minimap_frame;
  Matrix* world = FrameMatrix(frame, f::kWorld);
  *world = Identity();
  Matrix* view_projection = FrameMatrix(frame, f::kViewProjection);
  MatrixCopy(g, view_projection, &pass->view_projection);
  *At<u32_be>(kDrawKey) = draw_pass->key;
  *At<u32_be>(kDrawKey2) = draw_pass->key_2;
  MatrixCopy(g, At<Matrix>(kSceneView), &pass->view);

  ModelList& models = set->parts.list_1000;
  int32_t count = models.count;
  const RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  if (race != nullptr && race->play_mode == RaceData::kPlayCareer) {
    const uint32_t flags = race->course_flags;
    if ((flags & 0x20) != 0) {
      count = 4;
    } else if ((flags & 0x4) != 0 && (flags & 0x8) != 0) {
      count = 3;
    } else {
      count = (flags & 0x10) != 0 ? 2 : 1;
    }
  }
  DrawRange* range = At<DrawRange>(frame.Local(f::kRange));
  for (int32_t i = 0; i < count; i++) {
    const int32_t slot = models.models.Walk(uint32_t(i))->slot;
    SceneryModel* model = At<SceneryModel>(*models.models.ItemAt(slot));
    model->model.texture_provider.address = 0;
    for (int32_t shape = 0; shape < int32_t(model->model.shape_count); shape++) {
      range->near = kCourseNear;
      range->far = kCourseFar;
      range->unknown_8 = 0.0f;
      range->unknown_12 = 0.0f;
      SceneryModelDrawShape(g, model, view_projection, world, uint32_t(shape), 0, nullptr, range,
                            0);
    }
  }
}

// One of the course's points as a point marker at the map's scale (rows 0 to
// 2 of each point entry in the first color, row 3 in the second); points
// below -1000 aren't drawn.
void MinimapDrawPoint(Guest& g, const guest::StackFrame& frame, const SetList* points,
                      int32_t entry, int32_t row, uint32_t scale_at, CameraPass* pass) {
  namespace f = minimap_frame;
  Matrix* matrix = FrameMatrix(frame, f::kPointMatrix);
  MapScaling(g, frame, scale_at, matrix);
  Vector* point = FrameVector(frame, f::kPoint);
  SetListPoint(points, point, entry, row, 0);
  g.ctx.fpscr.disableFlushMode();
  if (point->y < kPointFloor) {
    return;
  }
  point->y = 0.0f;
  MatrixMultiplyTranslation(g, matrix, matrix, point);
  MinimapDrawMarker(g, kPointMarker, pass, At<MapTriangle::Color>(frame.Local(f::kColor)),
                    matrix);
}

// The course set's points the race turns on: rows 0 to 2 of each in light
// purple, row 3 in light blue.
void MinimapDrawPoints(Guest& g, const guest::StackFrame& frame, CourseSet* set,
                       CameraPass* pass) {
  namespace f = minimap_frame;
  PointList& list = set->parts.point_list;
  const SetList* points = reinterpret_cast<const SetList*>(&list);
  for (int32_t entry = 0; entry < list.point_buffer_count; entry++) {
    if (!PointListIsEntryOn(entry)) {
      continue;
    }
    auto* color = At<MapTriangle::Color>(frame.Local(f::kColor));
    *color = MapTriangle::Color{168, 124, 255, 255};
    for (int32_t row = 0; row < 3; row++) {
      MinimapDrawPoint(g, frame, points, entry, row, f::kPointScale, pass);
    }
    auto* second = At<MapTriangle::Color>(frame.Local(f::kSecondColor));
    *second = MapTriangle::Color{103, 252, 255, 255};
    *color = *second;
    MinimapDrawPoint(g, frame, points, entry, 3, f::kSecondScale, pass);
  }
}

// The marker colors by type (made once): yellow, red, cyan, magenta, green.
MapTriangle::Color* MarkerColors(Guest& g) {
  u32_be* guard = At<u32_be>(kMarkerColorsGuard);
  auto* colors = At<MapTriangle::Color>(kMarkerColors_);
  if ((*guard & 1) == 0) {
    *guard = *guard | 1;
    const MapTriangle::Color made[kMarkerColors] = {
        {255, 241, 0, 255}, {255, 66, 23, 255}, {0, 255, 255, 255},
        {255, 80, 255, 255}, {34, 172, 54, 255},
    };
    for (int i = 0; i < kMarkerColors; i++) {
      colors[i] = made[i];
    }
    g.Call(sub_8258C7E8, kMarkerColorsCleanUp);  // atexit
  }
  return colors;
}

// The racer's marker type and car (0 to place it by its route point), or
// kNoMarker. The players' cars are type 0, or 1 when in a system link race
// the stage isn't type 1 and it's the other console's car.
int32_t RacerMarker(Guest& g, const guest::StackFrame& frame, RaceRacer* entry, int32_t index,
                    uint32_t player_branch, Vehicle** vehicle) {
  namespace f = minimap_frame;
  *vehicle = nullptr;
  const uint32_t flags = entry->flags;
  const bool first = (flags & RaceRacer::kHuman) != 0;
  if (first || (flags & RaceRacer::kSecondHuman) != 0) {
    *vehicle = RaceRacerVehicle(uint32_t(index));
    RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
    if (race->play_mode != RaceData::kPlaySystemLink) {
      return 0;
    }
    Stage* stage = At<Stage>(frame.Local(f::kTurn));
    StagesCopy(g, stage, &race->stages, -1);
    if (stage->unknown_0 == 1) {
      return 0;
    }
    const bool host = At<u32_be>(kLinkMode)[1] != 0;
    return host == !first ? 1 : 0;
  }
  if ((flags & RaceRacer::kEntry) == 0 || (flags & RaceRacer::kRestart) != 0) {
    return kNoMarker;
  }
  return MinimapRacerMarkerType(g, entry, player_branch);
}

// The racer's marker matrix at kMarker: the map's scaling, a quarter turn
// and its car's draw matrix (on the ground), or without a car the turn of
// its route point's direction and the point.
void RacerMarkerMatrix(Guest& g, const guest::StackFrame& frame, const RaceRacer* entry,
                       Vehicle* vehicle) {
  namespace f = minimap_frame;
  Matrix* marker = FrameMatrix(frame, f::kMarker);
  *marker = Identity();
  Matrix* turn = FrameMatrix(frame, f::kTurn);
  if (vehicle != nullptr) {
    Matrix* car = FrameMatrix(frame, f::kCarMatrix);
    g.Call(sub_8258CB90, car, &vehicle->dynamics.matrix_3312, 64u);  // memcpy
    car->position.y = 0.0f;
    MapScaling(g, frame, f::kCarScale, marker);
    g.ctx.fpscr.disableFlushMode();
    MatrixRotationY(turn, double(kQuarterTurn));
    MatrixMultiply(g, marker, marker, turn);
    MatrixMultiply(g, marker, marker, car);
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  const track_route::Route* route = At<track_route::Route>(track_route::kRoute);
  const track_route::Slice& slice =
      route->SectionAt(uint16_t(entry->place.section))->SliceAt(entry->place.slice);
  const float angle = float(crt::ArcTan2(g, double(float(slice.forward_x)),
                                             double(float(slice.forward_z))));
  Vector* origin = FrameVector(frame, f::kRouteOrigin);
  *origin = Vector{slice.center.x, 0.0f, slice.center.z, 1.0f};
  MapScaling(g, frame, f::kRouteScale, marker);
  g.ctx.fpscr.disableFlushMode();
  MatrixRotationY(turn, double(angle));
  MatrixMultiply(g, marker, marker, turn);
  MatrixMultiplyTranslation(g, marker, marker, origin);
}

// The racers' markers: each sorted into a group by its type and the blink
// phase (so the colors cycle), then each group's markers drawn as cars in
// its color.
void MinimapDrawRacers(Guest& g, const guest::StackFrame& frame, CameraPass* pass) {
  namespace f = minimap_frame;
  MarkerGroup* groups = At<MarkerGroup>(frame.Local(f::kGroups));
  const MapTriangle::Color* colors = MarkerColors(g);
  for (int i = 0; i < kMarkerGroups; i++) {
    for (Matrix& item : groups[i].list.items) {  // Matrix::Matrix (sub_8209B158)
      item.right.w = 1.0f;
      item.up.w = 1.0f;
      item.forward.w = 1.0f;
      item.position.w = 1.0f;
    }
  }
  for (int i = 0; i < kMarkerGroups; i++) {
    MarkerGroup& group = groups[i];
    group.type = -1;
    group.color = MapTriangle::Color{0, 0, 0, 1};
    group.list.links()->Reset();
  }
  if (VehicleGet(0) != nullptr) {
    RaceRacers* racers = At<RaceRacers>(*At<u32_be>(kRaceRacersPointer));
    const RaceRacer* player = RaceFindPlayerEntry(racers, true);
    const track_route::Route* route = At<track_route::Route>(track_route::kRoute);
    const uint32_t player_branch = route->SectionAt(uint16_t(player->place.section))->branch;
    for (int32_t i = 0; i < racers->entry_count;
         i++, racers = At<RaceRacers>(*At<u32_be>(kRaceRacersPointer))) {
      RaceRacer* entry = &racers->entries[i];
      Vehicle* vehicle;
      const int32_t type = RacerMarker(g, frame, entry, i, player_branch, &vehicle);
      if (type == kNoMarker) {
        continue;
      }
      MarkerGroup& group = groups[(type + int32_t(*At<u32_be>(kBlinkPhase))) % kMarkerGroups];
      if (group.type == -1) {
        group.type = type;
        group.color = colors[type];
      }
      RacerMarkerMatrix(g, frame, entry, vehicle);
      if (uint16_t(group.list.count) < 80) {
        MarkerListInsert(g, &group.list, FrameMatrix(frame, f::kMarker),
                         uint32_t(int32_t(group.list.count)));
      }
    }
  }
  for (int i = 0; i < kMarkerGroups; i++) {
    MarkerGroup& group = groups[i];
    if (group.type == -1) {
      continue;
    }
    for (uint32_t n = 0; n < uint32_t(int32_t(group.list.count)); n++) {
      Matrix* copied = FrameMatrix(frame, f::kCopied);
      MarkerListCopy(g, copied, &group.list, n);
      MinimapDrawMarker(g, kCarMarker, pass, &group.color, copied);
    }
  }
}

// The blink clock: the phase steps every five draws and wraps after 5.
void StepBlink() {
  u32_be& frames = *At<u32_be>(kBlinkFrames);
  u32_be& phase = *At<u32_be>(kBlinkPhase);
  frames = frames + 1;
  if (frames > 4) {
    frames = 0;
    phase = phase + 1;
    if (int32_t(phase) > 5) {
      phase = 0;
    }
  }
}

// Minimap::Draw (sub_820F5610): the course from above, its points, the
// racers' markers, then the blink clock stepped. Nothing (the clock
// included) without models in the course set's second list. The marker
// groups' matrices are destroyed with an empty destructor (sub_821611F0),
// left out.
void MinimapDraw(Guest& g, SceneryManager* manager, SceneryDrawPass* draw_pass) {
  guest::StackFrame frame(g.ctx, minimap_frame::kSize);
  CourseSet* set = manager->course_set;
  CameraPass* pass = Element<CameraPass>(kCameraPasses, uint32_t(draw_pass->camera_pass));
  if (set->parts.list_1000.count == 0) {
    return;
  }
  MinimapDrawCourse(g, frame, set, draw_pass, pass);
  MinimapDrawPoints(g, frame, set, pass);
  MinimapDrawRacers(g, frame, pass);
  StepBlink();
}

}  // namespace
}  // namespace game

// Minimap::Draw: r3 the scenery manager, r4 the draw pass. Called from
// subtick's wrapper.
void hooks::NativeRaceHud_MinimapDraw(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_race_hud)) {
    __imp__sub_820F5610(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::MinimapDraw(g, At<game::SceneryManager>(ctx.r3.u32),
                    At<game::SceneryDrawPass>(ctx.r4.u32));
}
