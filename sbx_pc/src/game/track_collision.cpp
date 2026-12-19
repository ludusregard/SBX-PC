// Track collision: mesh and route file load/free, track positions (cell,
// ground height, color and normal), the ground and wall queries, and the
// collision world's race tick and reset. The track position's two full
// searches, the vector library and the world's own update stay recompiled.
//
// Replays depend on every float here: each uses the game's operations in its
// order. Fused multiply-adds round once via a double fma (MulAdd, MulSub);
// vector dot products and normalizes copy the recompiled SIMD steps, with
// flush to zero around them as it has it.

#include "game/collision.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/track_collision.h"

#include <simde/x86/sse4.1.h>

#include <algorithm>
#include <cmath>

#include "base/settings.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/track_route.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

SBX_SETTING_BOOL(native_track_collision, true, "Overrides", "Race", "Track collision.");

namespace {
using game::TrackCollisionResetWorld;
using game::CourseIndex;

using game::BoxFace;
using game::BoxShape;
using game::CollisionHit;
using game::CollisionShape;
using game::GroundResult;
using game::RaceData;
using game::Vehicle;
using game::Racers;
using game::RoutePosition;
using game::Shape;
using game::TestedWall;
using game::TrackCell;
using game::TrackLink;
using game::TrackMesh;
using game::TrackMeshFile;
using game::TrackMeshScratch;
using game::TrackOutlinePoint;
using game::TrackSection;
using game::TrackSlice;
using game::TrackTriangle;
using game::TrackVertex;
using game::TrackWall;
using game::Vector;
using game::vu::VectorMode;
using game::WallQuery;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using guest::i16_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

bool On() { return SBX_GET(native_track_collision); }

// --- The route (game/track_route.h) ---
using RouteFile = game::track_route::File;
using RouteList = game::track_route::List;
using RouteSlice = game::track_route::Slice;
using game::track_route::Route;


constexpr uint32_t kAllocFlags = 0x801000;  // MEM_COMMIT and 0x800000, as the game asks.
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

uint32_t VirtualAlloc(Guest& g, uint32_t size) {
  return g.Call(sub_82292DD8, 0u, size, kAllocFlags, kPageReadWrite);
}

void VirtualFree(Guest& g, uint32_t block) { g.Call(sub_82292D70, block, 0u, kMemRelease); }

// --- Floats ---

// No flush to zero. Natives here run in it and restore it after each call
// into recompiled code.
void ScalarMode(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c and a * b - c, each rounded once.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }

// An offset on the ground plane.
struct Flat {
  float x, z;
};

// Above 0 when b is clockwise of a, seen from above.
float Cross(Flat a, Flat b) { return MulSub(b.x, a.z, b.z * a.x); }

Flat Offset(const TrackVertex& v, const Vector& from) { return {v.x - from.x, v.z - from.z}; }
Flat Offset(const TrackOutlinePoint& v, const Vector& from) { return {v.x - from.x, v.z - from.z}; }

// As the recompiled code holds it: x in the last lane.
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }

using game::vu::FromLanes;

// The dot of x, y and z in every lane.
simde__m128 Dot3Lanes(simde__m128 a, simde__m128 b) { return simde_mm_dp_ps(a, b, 0xEF); }

float Dot3(Guest& g, const Vector& a, const Vector& b) {
  VectorMode mode(g);
  return simde_mm_cvtss_f32(Dot3Lanes(Lanes(a), Lanes(b)));
}

// Reciprocal square root estimate plus one Newton step; zero stays zero.
// Every lane is scaled, w too.
Vector Normalized(Guest& g, const Vector& v) {
  VectorMode mode(g);
  return FromLanes(game::vu::Normalize(Lanes(v)));
}

// The vector unit's cross product: permutes, a multiply, a negated
// multiply-subtract.
template <int kOrder>
simde__m128 Permute(simde__m128 v) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), kOrder));
}

Vector CrossProduct(Guest& g, const Vector& a, const Vector& b) {
  VectorMode mode(g);
  const simde__m128 la = Lanes(a), lb = Lanes(b);
  const simde__m128 product = simde_mm_mul_ps(Permute<0x9C>(lb), Permute<0x78>(la));
  const simde__m128 crossed =
      simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(Permute<0x78>(lb), Permute<0x9C>(la)), product),
                      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
  return FromLanes(crossed);
}

void VectorCopy(Guest& g, Vector* to, const Vector* from) {
  *to = *from;
  ScalarMode(g);
}

// Unit direction from `end` to `start`; returns the length.
double Direction(Guest& g, Vector* to, const Vector* start, const Vector* end) {
  ScalarMode(g);
  return double(game::vec::Direction(*to, *start, *end));  // Vec3::Direction
}

// --- The game's objects ---

TrackMesh* Mesh() { return At<TrackMesh>(game::kTrackMesh); }
Route* CourseRoute() { return At<Route>(game::track_route::kRoute); }

uint32_t RaceDataAddress() { return *At<u32_be>(game::kRaceDataHolder); }
RaceData* RaceTrack() { return At<RaceData>(RaceDataAddress()); }
RaceData* TheRace() { return At<RaceData>(RaceDataAddress()); }

// Mode 2 is the normal races. camera_flags 0x20 and 0x40 are stage flags
// the walls read.
int32_t RaceMode() { return int32_t(TheRace()->race_mode); }
bool StageHasWallFlags() { return (TheRace()->camera_flags & 0x60) != 0; }

TrackSection* Section(const TrackMesh* mesh, int32_t number) { return mesh->file->Section(number); }

// Search order for nearby slices.
constexpr int32_t kSliceOffsets[4] = {1, -1, 2, -2};

// 4 and 20 are slow surfaces, a track position's flag 1.
int32_t SurfaceKind(uint8_t kind) {
  if (kind >= 9) {
    return kind == 20 ? 4 : 0;
  }
  return kind;
}

bool IsSlowSurface(int32_t kind) { return kind == 4 || kind == 20; }

// --- The mesh and route files ---

// TrackMesh::InitScratch
uint32_t InitScratch(Guest& g, TrackMeshScratch* scratch) {
  scratch->unknown_0 = 0;
  scratch->block = VirtualAlloc(g, 8192);
  return scratch->block;
}

// TrackMesh::Prepare
void PrepareMesh(Guest& g, TrackMesh* mesh) {
  mesh->state = TrackMesh::kLoading;
  mesh->file = nullptr;
  mesh->scratch.address = VirtualAlloc(g, sizeof(TrackMeshScratch));
  InitScratch(g, mesh->scratch);
}

// TrackMesh::Free: leaves the state as it is.
void FreeMesh(Guest& g, TrackMesh* mesh) {
  if (TrackMeshScratch* scratch = mesh->scratch) {
    VirtualFree(g, scratch->block);
    VirtualFree(g, mesh->scratch.address);
    mesh->scratch = nullptr;
  }
  if (mesh->file) {
    VirtualFree(g, mesh->file.address);
    mesh->file = nullptr;
  }
}

void Relocate(u32_be& field, uint32_t file) { field += file; }

// TrackMesh::OnLoaded: archive callback.
void MeshOnLoaded(TrackMesh* mesh) {
  TrackMeshFile* file = mesh->file;
  const uint32_t base = AddressOf(file);
  Relocate(file->sections, base);
  for (uint32_t i = 0; i < file->section_count; i++) {
    Relocate(*Element<u32_be>(file->sections, i), base);
  }
  mesh->state = TrackMesh::kLoaded;
}

constexpr uint32_t kMeshOnLoaded = 0x820F6890;
constexpr uint32_t kRouteOnLoaded = 0x820F8F30;

void LoadFile(Guest& g, u32_be& file, uint32_t asset, uint32_t on_loaded, void* owner) {
  const uint32_t size = g.Call(sub_820A0860, asset);  // Archive::Size
  const uint32_t block = VirtualAlloc(g, size);
  file = block;
  g.Call(sub_8209DF80, asset, block, on_loaded, owner, 0u, 0u);  // Archive::Load
}

// TrackMesh::Load
void LoadMesh(Guest& g, TrackMesh* mesh, uint32_t asset) {
  LoadFile(g, mesh->file.address, asset, kMeshOnLoaded, mesh);
}

// TrackRoute::Load
void LoadRoute(Guest& g, Route* route, uint32_t asset) {
  LoadFile(g, route->file.address, asset, kRouteOnLoaded, route);
}

// TrackRoute::Prepare
void PrepareRoute(Route* route) {
  route->state = TrackMesh::kLoading;
  route->file = nullptr;
}

// TrackRoute::Free
void FreeRoute(Guest& g, Route* route) {
  route->state = TrackMesh::kFreed;
  VirtualFree(g, route->file.address);
  route->file = nullptr;
}

// Raises the slices' low limits, or lowers their high limits, to the list's values.
void ApplyRouteList(Route* route, const RouteList* list) {
  const uint32_t items = AddressOf(list) + offsetof(RouteList, items);
  for (int32_t i = 0; i < int32_t(list->count); i++) {
    const RouteList::Item& item = *Element<RouteList::Item>(items, uint32_t(i));
    const int16_t section = item.section;
    const int16_t slice = item.slice;
    if (section < 0 || slice < 0) {
      continue;
    }
    RouteSlice* record = route->MutableSlice(uint32_t(section), slice);
    const float value = item.value;
    if (list->sets_high == 0) {
      if (value > record->low) {
        record->low = value;
      }
    } else if (value < record->high) {
      record->high = value;
    }
  }
}

// TrackRoute::OnLoaded: archive callback. Applies the race's route_bits lists.
void RouteOnLoaded(Route* route) {
  RouteFile* file = route->file;
  const uint32_t base = AddressOf(file);
  Relocate(file->sections.address, base);
  for (uint32_t i = 0; i < file->section_count; i++) {
    Relocate(*Element<u32_be>(file->sections.address, i), base);
  }
  Relocate(file->corners, base);
  for (uint32_t i = 0; i < file->corner_count; i++) {
    Relocate(*Element<u32_be>(file->corners, i), base);
  }
  Relocate(file->lists, base);
  for (uint32_t i = 0; i < 12; i++) {
    Relocate(*Element<u32_be>(file->lists, i), base);
  }
  for (uint32_t bit = 0; bit < 12; bit++) {
    if ((RaceTrack()->route_bits & (1u << bit)) == 0) {
      continue;
    }
    const RouteList* list = *Element<ptr<RouteList>>(file->lists, bit);
    if (list->count != 0) {
      ApplyRouteList(route, list);
    }
  }
  route->slice_total = 0;
  for (int32_t i = 0; i < int32_t(route->file->section_count); i++) {
    route->slice_total += uint32_t(int32_t(route->SectionAt(uint16_t(i))->slice_count));
  }
  route->state = TrackMesh::kLoaded;
}

// --- The cells ---

// TrackMesh::SliceKind
uint16_t SliceKind(const TrackMesh* mesh, const RoutePosition* position) {
  return Section(mesh, int16_t(position->cell_section))->Slice(int16_t(position->cell_slice))->kind;
}

// TrackMesh::SliceContains: outline corners go counterclockwise seen from above.
bool SliceContains(const TrackSlice* slice, const TrackOutlinePoint* outline, const Vector& point) {
  const float height = slice->height;
  const float y = point.y;
  if (y > height + 1000.0f) {
    return false;
  }
  if (y < height - 1000.0f) {
    return false;
  }
  const uint32_t outline_address = AddressOf(outline);
  auto corner = [&](int i) -> const TrackOutlinePoint& {
    return *Element<TrackOutlinePoint>(outline_address, slice->corners[i]);
  };
  const int count = slice->corners[3] != 0xFFFF ? 4 : 3;
  float sum_x = 0.0f;
  float sum_z = 0.0f;
  for (int i = 0; i < count; i++) {
    sum_x = corner(i).x + sum_x;
    sum_z = corner(i).z + sum_z;
  }
  const float inverse = 1.0f / float(count);
  const float off_x = std::fabs(MulSub(inverse, sum_x, point.x));
  const float off_z = std::fabs(MulSub(inverse, sum_z, point.z));
  if (off_x > 250.0f || off_z > 250.0f) {
    return false;
  }
  if (MulAdd(off_z, off_z, off_x * off_x) > 62500.0f) {
    return false;
  }
  for (int i = 0; i < count; i++) {
    const Flat a = Offset(corner(i), point);
    const Flat b = Offset(corner((i + 1) % count), point);
    if (Cross(a, b) > 0.001f) {
      return false;
    }
  }
  return true;
}

bool SliceContains(const TrackSection* section, int32_t slice, const Vector& point) {
  return SliceContains(section->Slice(slice), section->OutlinePoint(0), point);
}

// TrackMesh::FindSlice: `near` -1 searches all slices.
int32_t FindSlice(const TrackSection* section, int32_t near, const Vector& point) {
  int32_t first = 0;
  int32_t end = int16_t(section->slice_count);
  if (near != -1) {
    first = std::max(near - 4, 0);
    end = std::min(near + 4, end);
  }
  for (int32_t i = first; i < end; i++) {
    if (SliceContains(section, i, point)) {
      return i;
    }
  }
  return -1;
}

// TrackPosition::CrossSection: for a slice past either end of its section.
// Tries near the old slice, then linked sections, then the section's other
// end. Returns whether one was found.
bool CrossSection(RoutePosition* position, const TrackMesh* mesh, const Vector& point) {
  bool found = false;
  uint16_t section_number = position->cell_section;
  const TrackSection* section = Section(mesh, int16_t(section_number));
  int16_t slice = int16_t(position->cell_slice);
  const int16_t near = int16_t(FindSlice(section, slice >= 0 ? slice : 0, point));
  if (near != -1) {
    slice = near;
    found = true;
  }
  if (slice < 0 || slice >= int16_t(section->slice_count)) {
    for (const TrackLink& link : section->links) {
      if (link.from_slice == 0xFFFF) {
        continue;
      }
      const TrackSection* to = Section(mesh, int16_t(link.section));
      const int16_t there = int16_t(FindSlice(to, int16_t(link.slice), point));
      if (there != -1) {
        section_number = link.section;
        slice = there;
        section = to;
        found = true;
        break;
      }
    }
  }
  const uint16_t count = section->slice_count;
  int16_t from_end = -1;
  if (slice < 0) {
    from_end = int16_t(FindSlice(section, int16_t(count - 1), point));
  } else if (slice >= int16_t(count)) {
    from_end = int16_t(FindSlice(section, 0, point));
  }
  if (from_end != -1) {
    slice = from_end;
    found = true;
  }
  if (slice < 0 || slice >= int16_t(count)) {
    slice = 0;
  }
  position->cell_section = section_number;
  position->cell_slice = uint16_t(slice);
  return found;
}

// TrackSection::Outcode: where a point lies against the section's bounds, 10 out on
// each side: 1 / 2 below / above x, 4 / 8 below / above y, 16 / 32 below / above z.
uint32_t SectionOutcode(const TrackMesh* mesh, const Vector& point, int16_t number) {
  constexpr float kMargin = 10.0f;
  const TrackSection* section = Section(mesh, number);
  uint32_t code = 0;
  if (!(point.x >= section->min_x - kMargin)) {
    code = 1;
  } else if (!(point.x <= section->max_x + kMargin)) {
    code = 2;
  }
  const float half_height = section->half_height;
  const float center_y = section->center_y;
  if (!(point.y >= (center_y - half_height) - kMargin)) {
    code |= 4;
  } else if (!(point.y <= (half_height + center_y) + kMargin)) {
    code |= 8;
  }
  if (!(point.z >= section->min_z - kMargin)) {
    code |= 16;
  } else if (!(point.z <= section->max_z + kMargin)) {
    code |= 32;
  }
  return code;
}

// TrackSection::NearestSlice: the first slice whose outline holds the point (*nearest
// 0), else the one whose corners' center is nearest in x and z, within 250 and nearer
// than *nearest (which gets its distance squared); -1 for none. Slices more than 1000
// above or below the point are passed over.
int32_t NearestSlice(const TrackSection* section, const Vector& point, f32_be* nearest) {
  constexpr float kHeightRange = 1000.0f;
  constexpr float kRangeSquared = 62500.0f;
  const TrackOutlinePoint* outline = section->OutlinePoint(0);
  const uint32_t outline_address = AddressOf(outline);
  float best = *nearest;
  int32_t found = -1;
  for (int32_t i = 0; i < int16_t(section->slice_count); i++) {
    const TrackSlice* slice = section->Slice(i);
    const float height = slice->height;
    if (point.y > height + kHeightRange || !(point.y >= height - kHeightRange)) {
      continue;
    }
    const int count = slice->corners[3] != 0xFFFF ? 4 : 3;
    float sum_x = 0.0f;
    float sum_z = 0.0f;
    for (int k = 0; k < count; k++) {
      const TrackOutlinePoint& corner = *Element<TrackOutlinePoint>(outline_address, slice->corners[k]);
      sum_x = corner.x + sum_x;
      sum_z = corner.z + sum_z;
    }
    const float inverse = 1.0f / float(count);
    const float off_x = inverse * sum_x - point.x;
    const float off_z = inverse * sum_z - point.z;
    const float distance = MulAdd(off_z, off_z, off_x * off_x);
    if (distance > kRangeSquared) {
      continue;
    }
    if (!(best <= distance)) {
      *nearest = distance;
      best = distance;
      found = i;
    }
    if (SliceContains(slice, outline, point)) {
      *nearest = 0.0f;
      return i;
    }
  }
  return found;
}

// TrackPosition::SearchNearest: every section whose bounds hold the point, for its
// nearest slice. The last found is kept; a slice that holds the point ends the search.
bool SearchNearest(RoutePosition* position, const Vector& point, const TrackMesh* mesh) {
  constexpr float kFarthest = 1000000.0f;
  f32_be nearest = kFarthest;
  bool found = false;
  for (int32_t i = 0; i < int32_t(mesh->file->section_count); i++) {
    const int16_t number = int16_t(i);
    if (SectionOutcode(mesh, point, number) != 0) {
      continue;
    }
    const int32_t slice = NearestSlice(mesh->file->Section(i), point, &nearest);
    if (slice == -1) {
      continue;
    }
    found = true;
    position->cell_slice = uint16_t(slice);
    position->cell_section = uint16_t(number);
    if (nearest == 0.0f) {
      break;
    }
  }
  return found;
}

// The sections TrackPosition::Search tried through links: up to 6, ended by -1
// (written at [6] when all 6 were tried). Writable.
constexpr uint32_t kSearchedSections = 0x826B57E4;
constexpr int kSearchedCount = 6;

// TrackPosition::Search: the position's section's links first, then every section
// not tried through them, for a slice that holds the point.
bool Search(RoutePosition* position, const Vector& point, const TrackMesh* mesh) {
  i16_be* searched = At<i16_be>(kSearchedSections);
  for (int i = 0; i < kSearchedCount; i++) {
    searched[i] = -1;
  }
  int32_t count = 0;
  if (int16_t(position->cell_section) != -1) {
    const TrackSection* section = Section(mesh, int16_t(position->cell_section));
    for (const TrackLink& link : section->links) {
      if (link.from_slice == 0xFFFF) {
        continue;
      }
      const int16_t number = int16_t(link.section);
      if (SectionOutcode(mesh, point, number) != 0) {
        continue;
      }
      const int32_t slice = FindSlice(mesh->file->Section(number), -1, point);
      if (slice != -1) {
        position->cell_slice = uint16_t(slice);
        position->cell_section = uint16_t(number);
        searched[count] = -1;
        return true;
      }
      searched[count] = number;
      count++;
    }
    searched[count] = -1;
  }
  const TrackMeshFile* file = mesh->file;
  for (int32_t i = 0; i < int32_t(file->section_count); i++) {
    bool tried = false;
    for (int32_t k = 0; k < count; k++) {
      if (int16_t(searched[k]) == i) {
        tried = true;
        break;
      }
    }
    if (tried || SectionOutcode(mesh, point, int16_t(i)) != 0) {
      continue;
    }
    const int32_t slice = FindSlice(file->Section(i), -1, point);
    if (slice != -1) {
      position->cell_slice = uint16_t(slice);
      position->cell_section = uint16_t(i);
      return true;
    }
  }
  return false;
}

// TrackPosition::FindCell: only a position left with no slice runs the full
// searches, which never ran in play. Returns 0, or -1 / -2 when the first / second
// full search found it, -3 when neither did.
int32_t FindCell(Guest& g, const TrackMesh* mesh, RoutePosition* position, const Vector* point) {
  const uint16_t start_slice = position->cell_slice;
  if (int16_t(position->cell_section) == -1) {
    Search(position, *point, mesh);
    ScalarMode(g);
    return 0;
  }
  const TrackSection* section = Section(mesh, int16_t(position->cell_section));
  const int16_t slice = int16_t(start_slice);
  if (SliceContains(section, slice, *point)) {
    return 0;
  }
  const int32_t count = int16_t(section->slice_count);
  const int16_t next1 = int16_t(slice + 1), back1 = int16_t(slice - 1);
  const int16_t next2 = int16_t(next1 + 1), back2 = int16_t(back1 - 1);
  const int16_t next3 = int16_t(next2 + 1), back3 = int16_t(back2 - 1);
  const struct {
    int16_t slice;
    bool ahead;
  } neighbors[6] = {{next1, true}, {back1, false}, {next2, true}, {back2, false}, {next3, true}, {back3, false}};
  for (const auto& neighbor : neighbors) {
    if (neighbor.ahead ? neighbor.slice >= count : neighbor.slice < 0) {
      continue;
    }
    if (SliceContains(section, neighbor.slice, *point)) {
      position->cell_slice = uint16_t(neighbor.slice);
      return 0;
    }
  }
  bool found = false;
  if (next1 >= count) {
    position->cell_slice = uint16_t(next1);
    found = CrossSection(position, mesh, *point);
  } else if (back1 <= 0) {
    position->cell_slice = uint16_t(back1);
    found = CrossSection(position, mesh, *point);
  } else {
    // A cell this section links to, from any slice.
    for (const TrackLink& link : section->links) {
      if (link.from_slice == 0xFFFF) {
        continue;
      }
      const TrackSection* to = Section(mesh, int16_t(link.section));
      if (SliceContains(to, int16_t(link.slice), *point)) {
        position->cell_section = link.section;
        position->cell_slice = link.slice;
        found = true;
        break;
      }
    }
  }
  if (found) {
    return 0;
  }
  // A slice of the sections the position's section links to.
  if (int16_t(position->cell_section) != -1) {
    const TrackSection* from = Section(mesh, int16_t(position->cell_section));
    for (const TrackLink& link : from->links) {
      if (link.from_slice == 0xFFFF) {
        continue;
      }
      const uint16_t to_number = link.section;
      const TrackSection* to = Section(mesh, int16_t(to_number));
      int16_t there = int16_t(FindSlice(to, int16_t(link.slice), *point));
      if (there == -1) {
        there = int16_t(FindSlice(to, -1, *point));
      }
      if (there != -1 && SliceContains(to, there, *point)) {
        position->cell_section = to_number;
        position->cell_slice = uint16_t(there);
        break;
      }
    }
  }
  if (position->cell_slice != 0xFFFF) {
    return 0;
  }
  if (Search(position, *point, mesh)) {
    ScalarMode(g);
    return -1;
  }
  if (SearchNearest(position, *point, mesh)) {
    ScalarMode(g);
    return -2;
  }
  ScalarMode(g);
  position->cell_slice = start_slice;
  return -3;
}

// --- The ground ---

// In x and z, within 0.001 of each edge.
bool TriangleContains(const TrackSection* section, const TrackTriangle* triangle, const Vector& point) {
  auto offset = [&](int i) { return Offset(*section->Vertex(triangle->vertices[i]), point); };
  const Flat a = offset(0);
  const Flat b = offset(1);
  if (Cross(a, b) > 0.001f) {
    return false;
  }
  const Flat c = offset(2);
  if (Cross(b, c) > 0.001f) {
    return false;
  }
  if (triangle->vertices[3] == TrackTriangle::kNoVertex) {
    return !(Cross(c, a) > 0.001f);
  }
  const Flat d = offset(3);
  if (Cross(c, d) > 0.001f) {
    return false;
  }
  return !(Cross(d, a) > 0.001f);
}

// TrackMesh::TriangleInSlice
int32_t TriangleInSlice(const TrackSection* section, int32_t slice_number, const Vector& point,
                        bool skip_slow) {
  const TrackSlice* slice = section->Slice(slice_number);
  const int32_t first = slice->first_triangle;
  const int32_t count = slice->triangle_count;
  for (int32_t i = 0; i < count; i++) {
    const TrackTriangle* triangle = section->Triangle(first + i);
    if (skip_slow && IsSlowSurface(SurfaceKind(triangle->surface_kind))) {
      continue;
    }
    if (TriangleContains(section, triangle, point)) {
      return first + i;
    }
  }
  return -1;
}

// TrackMesh::TriangleNormal: places are vertex indices 0 to 3.
Vector TriangleNormal(Guest& g, const TrackSection* section, const TrackTriangle* triangle, int b_place,
                      int a_place, int c_place) {
  const TrackVertex& a = *section->Vertex(triangle->vertices[a_place]);
  const TrackVertex& b = *section->Vertex(triangle->vertices[b_place]);
  const TrackVertex& c = *section->Vertex(triangle->vertices[c_place]);
  Vector normal;
  normal.x = MulSub(c.y - a.y, a.z - b.z, (a.y - b.y) * (c.z - a.z));
  normal.y = MulSub(c.z - a.z, a.x - b.x, (c.x - a.x) * (a.z - b.z));
  normal.z = MulSub(c.x - a.x, a.y - b.y, (c.y - a.y) * (a.x - b.x));
  normal.w = 1.0f;
  normal = Normalized(g, normal);
  normal.w = 1.0f;
  return normal;
}

// `to_on` is a vertex on the plane less the point.
float PlaneHeight(const Vector& n, Flat to_on, float on_y) {
  return MulAdd(to_on.z, n.z, to_on.x * n.x) / n.y + on_y;
}

// TrackMesh::QuadHeight: for a quad with its own height, averages the
// heights of the half the point is in along each diagonal.
float QuadHeight(Guest& g, Vector& normal, const TrackSection* section, const TrackTriangle* quad,
                 const Vector& point) {
  auto vertex = [&](int i) -> const TrackVertex& { return *section->Vertex(quad->vertices[i]); };
  const Flat d0 = Offset(vertex(0), point);
  const Flat d1 = Offset(vertex(1), point);
  const Flat d2 = Offset(vertex(2), point);
  const Flat d3 = Offset(vertex(3), point);
  // The diagonal 0-2: the half 0-1-2 or 0-2-3.
  const Vector first = Cross(d0, d2) > 0.0f ? TriangleNormal(g, section, quad, 0, 1, 2)
                                            : TriangleNormal(g, section, quad, 0, 2, 3);
  const float first_height = MulAdd(first.z, d0.z, first.x * d0.x) / first.y + vertex(0).y;
  // The diagonal 1-3: the half 1-2-3 or 0-1-3.
  Vector second;
  Flat second_on;
  float second_on_y;
  if (Cross(d1, d3) > 0.0f) {
    second = TriangleNormal(g, section, quad, 1, 2, 3);
    second_on = d1;
    second_on_y = vertex(1).y;
  } else {
    second = TriangleNormal(g, section, quad, 0, 1, 3);
    second_on = d0;
    second_on_y = vertex(0).y;
  }
  normal.x = (second.x + first.x) * 0.5f;
  normal.y = (second.y + first.y) * 0.5f;
  normal.z = (second.z + first.z) * 0.5f;
  const float second_height = PlaneHeight(second, second_on, second_on_y);
  normal = Normalized(g, normal);
  return (second_height + first_height) * 0.5f;
}

// TrackMesh::ColorAt: 0 to 1 per channel.
void ColorAt(Vector* out, const Vector& point, const TrackTriangle* triangle, const TrackVertex* vertices,
             const u16_be* colors) {
  const uint32_t vertex_table = AddressOf(vertices);
  const uint32_t color_table = AddressOf(colors);
  auto vertex = [&](uint16_t i) -> const TrackVertex& { return *Element<TrackVertex>(vertex_table, i); };
  uint16_t places[3] = {triangle->vertices[0], triangle->vertices[1], triangle->vertices[2]};
  if (triangle->vertices[3] != TrackTriangle::kNoVertex) {
    const TrackVertex& v0 = vertex(triangle->vertices[0]);
    const TrackVertex& v2 = vertex(triangle->vertices[2]);
    const Flat to_point = {point.x - v2.x, point.z - v2.z};
    const Flat to_v0 = {v0.x - v2.x, v0.z - v2.z};
    if (Cross(to_point, to_v0) < 0.0f) {
      places[0] = triangle->vertices[2];
      places[1] = triangle->vertices[3];
      places[2] = triangle->vertices[0];
    }
  }
  // 5 bits per channel, as 0 to 248.
  struct Channels {
    float r, g, b;
  };
  auto channels = [&](uint16_t i) -> Channels {
    const uint32_t c = *Element<u16_be>(color_table, i);
    return {float((c >> 7) & 0xF8), float((c >> 2) & 0xF8), float((c << 3) & 0xF8)};
  };
  const TrackVertex& p0 = vertex(places[0]);
  const TrackVertex& p1 = vertex(places[1]);
  const TrackVertex& p2 = vertex(places[2]);
  const Channels c0 = channels(places[0]);
  const Channels c1 = channels(places[1]);
  const Channels c2 = channels(places[2]);
  const float x02 = p0.x - p2.x, z02 = p0.z - p2.z;
  const float x01 = p0.x - p1.x, z01 = p0.z - p1.z;
  const float px2 = point.x - p2.x, pz2 = point.z - p2.z;
  const float scale = -1.0f / MulSub(z01, x02, z02 * x01);
  const float u = MulSub(z02, px2, x02 * pz2) * scale;
  const float v = MulSub(z01, px2, x01 * pz2) * scale;
  auto channel = [&](float k0, float k1, float k2) {
    const float along_u = (k0 - k1) * u;
    const float along_v = (k0 - k2) * v;
    return (along_u - along_v) - k2;
  };
  constexpr float kToUnit = 0.004032258f;  // 1 / 248
  out->x = channel(c0.r, c1.r, c2.r) * kToUnit;
  out->y = channel(c0.g, c1.g, c2.g) * kToUnit;
  out->z = channel(c0.b, c1.b, c2.b) * kToUnit;
}

// TrackMesh::FindTriangle: returns the slice found in, else -1.
int32_t FindTriangle(const TrackMesh* mesh, TrackSection** out_section, TrackTriangle** out_triangle,
                     const Vector& point, const RoutePosition& position) {
  uint32_t found_slice = position.cell_slice;
  const int16_t section_number = int16_t(position.cell_section);
  if (section_number == -1 || int16_t(position.cell_slice) == -1) {
    return -1;
  }
  *out_section = Section(mesh, section_number);
  const int16_t slice = int16_t(position.cell_slice);
  int32_t triangle = TriangleInSlice(*out_section, slice, point, false);
  // The slices beside it.
  if (triangle == -1) {
    for (int32_t offset : kSliceOffsets) {
      const int16_t s = int16_t(slice + offset);
      if (s < 0 || s >= int16_t((*out_section)->slice_count)) {
        continue;
      }
      TrackSection* section = Section(mesh, int16_t(position.cell_section));
      triangle = TriangleInSlice(section, s, point, false);
      if (triangle != -1) {
        found_slice = uint32_t(int32_t(s));
        *out_section = section;
        break;
      }
    }
  }
  // The links from this slice.
  if (triangle == -1) {
    const TrackSection* from = *out_section;
    for (const TrackLink& link : from->links) {
      const int16_t from_slice = int16_t(link.from_slice);
      if (from_slice == -1 || from_slice != int16_t(position.cell_slice)) {
        continue;
      }
      TrackSection* to = Section(mesh, int16_t(link.section));
      const uint16_t to_slice = link.slice;
      triangle = TriangleInSlice(to, int16_t(to_slice), point, false);
      if (triangle != -1) {
        found_slice = to_slice;
        *out_section = to;
        break;
      }
    }
  }
  // The links from within two slices, and the slices beside where they lead.
  if (triangle == -1) {
    for (int k = 0; k < TrackSection::kLinks && triangle == -1; k++) {
      const TrackLink& link = (*out_section)->links[k];
      const int16_t from_slice = int16_t(link.from_slice);
      if (from_slice == -1) {
        continue;
      }
      const int32_t here = int16_t(position.cell_slice);
      if (from_slice < here - 2 || from_slice > here + 2) {
        continue;
      }
      const int16_t to_number = int16_t(link.section);
      if (to_number < 0) {
        continue;
      }
      TrackSection* to = Section(mesh, to_number);
      const uint16_t to_slice = link.slice;
      if (from_slice != here) {
        triangle = TriangleInSlice(to, int16_t(to_slice), point, false);
        if (triangle != -1) {
          found_slice = to_slice;
          *out_section = to;
          break;
        }
      }
      for (int32_t offset : kSliceOffsets) {
        const int16_t s = int16_t(int16_t(to_slice) + offset);
        if (s < 0 || s >= int16_t(to->slice_count)) {
          continue;
        }
        triangle = TriangleInSlice(to, s, point, false);
        if (triangle != -1) {
          found_slice = uint32_t(int32_t(s));
          *out_section = to;
          break;
        }
      }
    }
  }
  if (triangle == -1) {
    return -1;
  }
  *out_triangle = (*out_section)->Triangle(triangle);
  return int32_t(found_slice);
}

// TrackMesh::GroundHeight: sets the point's y when the ground is within
// 100.0 and returns the surface kind; -2 when further, -1 with no ground. On
// a slow surface the ground is a non-slow triangle beside it, else 0.02
// lower.
int32_t GroundHeight(Guest& g, const TrackMesh* mesh, Vector* point, const RoutePosition* position,
                     Vector* color, Vector* normal) {
  Vector plane_normal;
  plane_normal.w = 1.0f;
  bool solid = true;
  if (color) {
    *color = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  }
  if (normal) {
    *normal = Vector{0.0f, 1.0f, 0.0f, 1.0f};
  }
  TrackSection* section = nullptr;
  TrackTriangle* triangle = nullptr;
  const int16_t slice = int16_t(FindTriangle(mesh, &section, &triangle, *point, *position));
  if (slice == -1) {
    return -1;
  }
  const int32_t kind = SurfaceKind(triangle->surface_kind);
  const TrackVertex* first = section->Vertex(triangle->vertices[0]);
  if (IsSlowSurface(kind)) {
    int32_t other = TriangleInSlice(section, slice, *point, true);
    if (other == -1) {
      for (int32_t offset : kSliceOffsets) {
        const int32_t s = slice + offset;
        if (s < 0 || s >= int16_t(section->slice_count)) {
          continue;
        }
        other = TriangleInSlice(section, s, *point, true);
        if (other != -1) {
          break;
        }
      }
    }
    if (other == -1) {
      solid = false;
    } else {
      triangle = section->Triangle(other);
      first = section->Vertex(triangle->vertices[0]);
    }
  }
  float height;
  if (triangle->vertices[3] != TrackTriangle::kNoVertex && (triangle->flags & 1)) {
    height = QuadHeight(g, plane_normal, section, triangle, *point);
  } else {
    plane_normal = TriangleNormal(g, section, triangle, 0, 1, 2);
    const float inverse = 1.0f / plane_normal.y;
    const float to_x = first->x - point->x;
    const float to_z = first->z - point->z;
    const float slope_x = inverse * plane_normal.x;
    const float slope_z = inverse * plane_normal.z;
    height = MulAdd(to_z, slope_z, slope_x * to_x) + first->y;
  }
  height = height + 0.005f;
  if (!solid) {
    height = height - 0.02f;
  }
  if (!(std::fabs(point->y - height) < 100.0f)) {
    return -2;
  }
  point->y = height;
  if (color) {
    ColorAt(color, *point, triangle, section->Vertices(), section->Colors());
  }
  if (normal) {
    plane_normal.w = 1.0f;
    *normal = Normalized(g, plane_normal);
  }
  return kind;
}

// The section and slice at +4.
game::track_route::Place* PlaceOf(RoutePosition* position) {
  return reinterpret_cast<game::track_route::Place*>(&position->section);
}

// TrackPosition::Update
void UpdatePosition(Guest& g, RoutePosition* position) {
  const TrackMesh* mesh = Mesh();
  guest::StackFrame frame(g.ctx, 144);
  // On the stack as the original keeps it: Follow's recompiled search is
  // handed it.
  game::track_route::Place* before = At<game::track_route::Place>(frame.Local(80));
  before->section = int16_t(position->section);
  before->slice = int16_t(position->slice);
  FindCell(g, mesh, position, &position->point);
  const float y = position->point.y;
  position->point.y = y + 0.5f;
  const int32_t kind = GroundHeight(g, mesh, &position->point, position, &position->color, &position->normal);
  if (!(kind > -1)) {
    position->point.y = y;
  }
  position->flags = 0;
  if (IsSlowSurface(kind)) {
    position->flags = RoutePosition::kOnSlowSurface;
  }
  switch (SliceKind(mesh, position)) {
    case 30:
      position->flags |= 2;
      break;
    case 31:
      position->flags |= 4;
      break;
    case 32:
      position->flags |= 8;
      break;
  }
  game::track_route::Follow(g, CourseRoute(), PlaceOf(position), &position->point, before);
  ScalarMode(g);
}

// TrackPosition::Init
void InitPosition(Guest& g, RoutePosition* position) {
  Route* route = CourseRoute();
  game::track_route::PointAt(g, route, &position->point, PlaceOf(position));
  ScalarMode(g);
  const RouteSlice* slice = route->MutableSlice(position->section, int16_t(position->slice));
  position->surface_kind = 0;
  position->flags = 0;
  position->cell_section = slice->mesh_section;
  position->cell_slice = slice->mesh_slice;
  UpdatePosition(g, position);
}

// --- The walls ---

TrackCell Cell(uint16_t section, uint16_t slice) {
  TrackCell cell;
  cell.section = int16_t(section);
  cell.slice = int16_t(slice);
  return cell;
}

// WallQuery::AddCell
bool AddCell(WallQuery* query, TrackCell cell) {
  const int32_t count = query->cell_count;
  const uint32_t cells = AddressOf(query->cells);
  for (int32_t i = 0; i < query->cell_count; i++) {
    const TrackCell& listed = *Element<TrackCell>(cells, uint32_t(i));
    if (listed.section == cell.section && listed.slice == cell.slice) {
      return false;
    }
  }
  *Element<TrackCell>(cells, uint32_t(count)) = cell;
  query->cell_count = query->cell_count + 1;
  return true;
}

// WallQuery::GatherCells
int32_t GatherCells(Guest& g, WallQuery* query, const TrackMesh* mesh) {
  Shape* box = game::CollisionShapeCurrent(g, query->shape);
  const uint32_t lower_corners = uint32_t(int32_t(g.CallVirtual(box, game::kShapeCornerCount)) / 2);  // Its corner count.
  query->cell_count = 0;
  for (uint32_t i = 0; i < lower_corners; i++) {
    // The corner's track position (BoxShape::CacheWord).
    const RoutePosition* position = At<RoutePosition>(g.CallVirtual(box, game::kShapeTrackPosition, i));
    const uint16_t section_number = position->cell_section;
    const uint16_t slice = position->cell_slice;
    if (!AddCell(query, Cell(section_number, slice))) {
      continue;
    }
    const TrackSection* section = Section(mesh, int16_t(position->cell_section));
    const int16_t after = int16_t(slice + 1);
    const int16_t before = int16_t(slice - 1);
    if (after < int16_t(section->slice_count)) {
      AddCell(query, Cell(section_number, uint16_t(after)));
    }
    if (before >= 0) {
      AddCell(query, Cell(section_number, uint16_t(before)));
    }
    for (const TrackLink& link : section->links) {
      const int16_t from = int16_t(link.from_slice);
      if (from == -1) {
        continue;
      }
      if (from == int16_t(position->cell_slice) || from == after || from == before) {
        AddCell(query, Cell(link.section, link.slice));
      }
    }
  }
  return query->cell_count;
}

// WallQuery::AddHit: reuses the last record once all are used.
uint32_t AddHit(Guest& g, WallQuery* query, uint32_t surface) {
  const int32_t room = int32_t(game::TheCollisionWorld()->query_capacity);  // CollisionWorld's hit room
  const int32_t count = query->hit_count;
  const int32_t index = room > count ? count : room - 1;
  CollisionHit* hit = Element<CollisionHit>(query->hits.address, uint32_t(index));
  if (room > count) {
    query->hit_count = count + 1;
  }
  hit->key = query->hit_key;
  hit->time = float(query->time);
  hit->depth = query->hit_depth * 1.05f;
  hit->surface = surface;
  hit->depth_again = query->hit_depth_again * 1.05f;
  hit->point.x = float(query->hit_point.x);
  hit->point.y = float(query->hit_point.y);
  hit->point.z = float(query->hit_point.z);
  hit->normal.x = float(query->hit_normal.x);
  hit->normal.y = float(query->hit_normal.y);
  hit->normal.z = float(query->hit_normal.z);
  hit->push.x = float(query->hit_push.x);
  hit->push.y = float(query->hit_push.y);
  hit->push.z = float(query->hit_push.z);
  return uint32_t(room);
}

constexpr uint32_t kWallSurface = 0x01000000;

constexpr uint8_t kCornerOrder[8] = {0, 2, 4, 6, 1, 3, 5, 7};

// Either way round.
bool BetweenEnds(float start, float end, float along) {
  if (start < end) {
    return !(start > along) && !(end < along);
  }
  return !(start < along) && !(end > along);
}

// WallQuery::CornersThroughWall
bool CornersThroughWall(Guest& g, WallQuery* query) {
  Shape* previous = At<Shape>(game::CollisionShapePrevious(g, query->shape));
  Shape* current = game::CollisionShapeCurrent(g, query->shape);
  bool hit = false;
  Vector motion;
  motion.w = 1.0f;
  for (uint32_t i = 0; i < g.CallVirtual(current, game::kShapeCornerCount); i++) {  // Its corner count.
    const uint32_t corner = (i < 8 ? kCornerOrder[i] : i) & 0xFF;
    const Vector& from = *At<Vector>(g.CallVirtual(previous, game::kShapeCorner, corner));  // BoxShape::Corner
    const Vector& to = *At<Vector>(g.CallVirtual(current, game::kShapeCorner, corner));
    ScalarMode(g);
    motion.x = to.x - from.x;
    motion.y = to.y - from.y;
    motion.z = to.z - from.z;
    if (motion.x == 0.0f && motion.z == 0.0f) {
      continue;
    }
    const Vector& normal = query->wall_normal;
    const float into = Dot3(g, normal, motion);
    if (!(into < 0.0f)) {
      continue;
    }
    const float distance = query->wall_distance;
    const float behind = Dot3(g, normal, to) - distance;
    if (!(behind < 0.0f)) {
      continue;
    }
    const float reach = MulAdd(into, 1.1f, distance);
    if (reach > Dot3(g, normal, from)) {
      continue;
    }
    const float depth = -behind;
    Vector pushed;
    pushed.x = to.x + normal.x * depth;
    pushed.y = to.y + normal.y * depth;
    pushed.z = to.z + normal.z * depth;
    pushed.w = 1.0f;
    const float along = Dot3(g, pushed, query->wall_direction);
    if (!BetweenEnds(query->wall_start_along, query->wall_end_along, along)) {
      continue;
    }
    query->hit_point = pushed;
    query->hit_normal = query->wall_normal;
    query->hit_push = query->hit_normal;
    query->hit_depth = depth;
    query->hit_depth_again = depth;
    query->hit_key = query->walls_tested;
    AddHit(g, query, kWallSurface);
    ScalarMode(g);
    hit = true;
  }
  return hit;
}

bool SpansApart(float a, float b, float c, float d) {
  if (a < b) {
    return (a > c && a > d) || (b < c && b < d);
  }
  return (a < c && a < d) || (b > c && b > d);
}

// Segments::Intersect2D: in x and z, worked out around the four points' mean.
bool SegmentsIntersect2D(const Vector& a, const Vector& b, const Vector& c, const Vector& d, Vector* out) {
  if (SpansApart(a.x, b.x, c.x, d.x) || SpansApart(a.z, b.z, c.z, d.z)) {
    return false;
  }
  const float ab_x = a.x - b.x, ab_z = a.z - b.z;
  const float side_c = MulAdd(c.z - a.z, ab_x, (a.x - c.x) * ab_z);
  const float side_d = MulAdd(d.z - a.z, ab_x, (a.x - d.x) * ab_z);
  if (side_d * side_c > 0.0f) {
    return false;
  }
  const float cd_x = c.x - d.x, cd_z = c.z - d.z;
  const float side_b = MulAdd(b.z - c.z, cd_x, (c.x - b.x) * cd_z);
  const float side_a = MulAdd(a.z - c.z, cd_x, (c.x - a.x) * cd_z);
  if (side_b * side_a > 0.0f) {
    return false;
  }
  const float mean_x = (((d.x + c.x) + b.x) + a.x) * 0.25f;
  const float mean_z = (((d.z + c.z) + b.z) + a.z) * 0.25f;
  const Flat a0 = {a.x - mean_x, a.z - mean_z}, b0 = {b.x - mean_x, b.z - mean_z};
  const Flat c0 = {c.x - mean_x, c.z - mean_z}, d0 = {d.x - mean_x, d.z - mean_z};
  const float ab0_x = a0.x - b0.x, ba0_z = b0.z - a0.z;
  const float cd0_x = c0.x - d0.x, dc0_z = d0.z - c0.z;
  const float cross_ab = MulSub(b0.x, a0.z, b0.z * a0.x);
  const float cross_cd = MulSub(d0.x, c0.z, d0.z * c0.x);
  const float denominator = MulSub(cd0_x, ba0_z, dc0_z * ab0_x);
  if (denominator == 0.0f) {
    return false;
  }
  const float inverse = 1.0f / denominator;
  const float x = MulSub(cross_cd, ab0_x, cd0_x * cross_ab);
  const float z = MulSub(dc0_z, cross_ab, cross_cd * ba0_z);
  out->x = MulAdd(x, inverse, mean_x);
  out->z = MulAdd(z, inverse, mean_z);
  return true;
}

// WallQuery::ModeSkips: for the per-layout wall kinds 16 to 41.
bool ModeSkips(uint32_t box_word) {
  if (box_word == 2) {
    return true;
  }
  const int32_t mode = RaceMode();
  if (mode < 3) {
    return true;
  }
  if (mode == 5) {
    const int32_t wall_mode =
        At<game::RaceProgress>(*At<u32_be>(game::kRaceProgress))->entry.wall_mode;
    if (wall_mode != 1 && wall_mode != 3) {
      return true;
    }
  } else if (mode == 6 || mode > 8) {
    return true;
  }
  return !StageHasWallFlags();
}

// WallQuery::IgnoresWall: `box_word` is the template shape's +112.
bool IgnoresWall(uint16_t kind, uint32_t box_word) {
  const RaceData* race = RaceTrack();
  auto for_layout = [&](int32_t layout) { return ModeSkips(box_word) || race->course != layout; };
  switch (kind) {
    case 2:
      return box_word == 2;
    case 3:
      return box_word == 0 && RaceMode() == 2 && !StageHasWallFlags();
    case 8:
      return box_word == 2 || RaceMode() != 2 || (race->course_flags & 0x10);
    case 9:
      return box_word == 2 || RaceMode() != 2 || ((race->course_flags & 0x4) && (race->course_flags & 0x8));
    case 10:
      return box_word == 2 || RaceMode() != 2 || (race->course_flags & 0x20);
    case 16: case 17: case 18: case 19: case 20: case 21: case 22:
      return for_layout(kind - 16);
    case 23: {
      if (ModeSkips(box_word)) {
        return true;
      }
      const int32_t layout = race->course;
      return layout < 4 || (layout > 5 && layout != 7);
    }
    case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37:
      return for_layout(kind - 19);
    case 38:
      return for_layout(21);
    case 39:
      return for_layout(22);
    case 40:
      return for_layout(19);
    case 41:
      return for_layout(20);
    case 50: case 51: case 52: case 53: case 54: case 55:
    case 56: case 57: case 58: case 59: case 60: case 61:
      return (race->route_bits & (1u << (kind - 50))) == 0;
    default:
      return true;
  }
}

// The world's up vector.
constexpr uint32_t kWallUp = 0x82628200;

constexpr float kOne = 1.0f;
constexpr float kHalf = 0.5f;

// From the game's two tables: -1 for the edges EdgesAcrossWall skips.
int32_t FaceOfEdge(uint32_t edge) {
  switch (edge) {
    case 0: case 5: return 2;
    case 2: case 6: return 0;
    case 4: case 7: return 3;
    case 8: case 11: return 5;
    default: return -1;
  }
}

// EdgesAcrossWall's temporaries, at the original's frame offsets.
struct EdgeTemporaries {
  Vector push;        // +80: which way the hit pushes the box.
  Vector offset;      // +96: a wall end less its crossing with the edge.
  Vector end_back;    // +112: the wall's end moved back along the push, then its crossing.
  Vector start_back;  // +128: and its start.
  Vector point;       // +144: the hit's point; first the edge's crossing with the wall.
  Vector end_out;     // +160: the wall's end moved out by the face, then its crossing.
  Vector start_out;   // +176
  Vector start_push;  // +192: from the start's crossing to the start, normalized.
  Vector end_push;    // +208
};

struct EdgeHit {
  const Vector* point;
  const Vector* push;
  double depth;
};

// Faces 1 and 4 are the box's top and bottom.
void WallEndsInside(Guest& g, const WallQuery* query, Shape* box, bool& start_in, bool& end_in) {
  start_in = true;
  end_in = true;
  for (uint32_t k = 0; k < g.CallVirtual(box, game::kShapeFaceCount); k++) {
    ScalarMode(g);
    if (k == 1 || k == 4) {
      continue;
    }
    const BoxFace& face = *At<BoxFace>(g.CallVirtual(box, game::kShapeFace, k));
    ScalarMode(g);
    if (start_in && face.distance < Dot3(g, face.direction, query->wall_start)) {
      start_in = false;
    }
    if (end_in && face.distance < Dot3(g, face.direction, query->wall_end)) {
      end_in = false;
    }
    if (!start_in && !end_in) {
      return;
    }
  }
  ScalarMode(g);
}

const BoxFace* FaceTowardWall(Guest& g, const WallQuery* query, Shape* box, uint32_t edge) {
  const int32_t index = FaceOfEdge(edge);
  if (index < 0) {
    return nullptr;
  }
  const BoxFace* face = At<BoxFace>(g.CallVirtual(box, game::kShapeFace, uint32_t(index)));
  ScalarMode(g);
  return Dot3(g, query->wall_normal, face->direction) < 0.0f ? face : nullptr;
}

// An edge that crosses the wall's line in x and z. The deeper end through the
// wall pushes along the normal; else, with the edge's face toward the wall,
// the wall ends inside the box push from their crossings with the edge; the
// longer wins, equal lengths sum at the crossings' mean.
bool EdgeCrossesWall(Guest& g, WallQuery* query, Shape* current, uint32_t edge, const Vector& a,
                     const Vector& b, float a_out, float b_out, float was_a_out, float was_b_out,
                     float a_move, float b_move, EdgeTemporaries* t, EdgeHit& hit) {
  constexpr float kLeastMove = -0.2f;  // 0x820029E0: the least move toward the wall.
  constexpr float kFaceOffset = 4.8f;  // 0x820068A4
  const Vector& normal = query->wall_normal;
  const Vector& start = query->wall_start;
  const Vector& end = query->wall_end;
  const float distance = query->wall_distance;
  const float a_depth = distance - a_out;
  const float b_depth = distance - b_out;
  if (a_move > kLeastMove && a_move < 0.0f) {
    a_move = kLeastMove;
  }
  if (b_move > kLeastMove && b_move < 0.0f) {
    b_move = kLeastMove;
  }
  const bool reversed = query->wall_start_along > query->wall_end_along;
  const float low = reversed ? query->wall_end_along : query->wall_start_along;
  const float high = reversed ? query->wall_start_along : query->wall_end_along;
  const float a_along = Dot3(g, query->wall_direction, a);
  const float b_along = Dot3(g, query->wall_direction, b);
  const bool a_through = a_depth > 0.0f && !(distance + a_move > was_a_out) && !(low > a_along) && !(a_along > high);
  const bool b_through = b_depth > 0.0f && !(distance + b_move > was_b_out) && !(low > b_along) && !(b_along > high);
  if (a_through || b_through) {
    const bool use_b = !a_through || (b_through && a_depth < b_depth);
    hit = {use_b ? &b : &a, &normal, double(use_b ? b_depth : a_depth)};
    return true;
  }

  const BoxFace* face = FaceTowardWall(g, query, current, edge);
  if (face == nullptr) {
    return false;
  }
  bool start_in, end_in;
  WallEndsInside(g, query, current, start_in, end_in);
  if (!start_in && !end_in) {
    return false;
  }
  const float out_x = face->direction.x * kFaceOffset;
  const float out_y = face->direction.y * kFaceOffset;
  const float out_z = face->direction.z * kFaceOffset;
  if (start_in) {
    t->start_out.x = start.x + out_x;
    t->start_out.z = start.z + out_z;
    t->start_out.w = kOne;
    t->start_out.y = out_y + start.y;
    start_in = SegmentsIntersect2D(a, b, start, t->start_out, &t->start_out);
    t->start_out.y = start.y;
  }
  if (end_in) {
    t->end_out.x = end.x + out_x;
    t->end_out.z = end.z + out_z;
    t->end_out.w = kOne;
    t->end_out.y = out_y + end.y;
    end_in = SegmentsIntersect2D(a, b, end, t->end_out, &t->end_out);
    t->end_out.y = end.y;
  }
  if (!start_in && !end_in) {
    return false;
  }
  // A push counts when it has a length and isn't along the face against the wall.
  auto push_from = [&](Vector* push, const Vector* wall_end, const Vector* crossing, bool& in) {
    const double length = Direction(g, push, wall_end, crossing);
    push->w = kOne;
    if (!(length > 0.0)) {
      in = false;
    }
    if (Dot3(g, *push, face->direction) > 0.0f && Dot3(g, *push, normal) < 0.0f) {
      in = false;
    }
    return length;
  };
  double start_length = 0.0;
  double end_length = 0.0;
  if (start_in) {
    start_length = push_from(&t->start_push, &start, &t->start_out, start_in);
  }
  if (end_in) {
    end_length = push_from(&t->end_push, &end, &t->end_out, end_in);
  }
  if (start_in && end_in && start_length == end_length) {
    t->push.x = t->end_push.x + t->start_push.x;
    t->push.y = t->end_push.y + t->start_push.y;
    t->push.z = t->end_push.z + t->start_push.z;
    t->push.w = kOne;
    t->point.w = kOne;
    t->point.x = (t->end_out.x + t->start_out.x) * kHalf;
    t->point.y = (t->end_out.y + t->start_out.y) * kHalf;
    t->point.z = (t->end_out.z + t->start_out.z) * kHalf;
    t->push = Normalized(g, t->push);
    t->push.w = kOne;
    hit = {&t->point, &t->push, start_length};
    return true;
  }
  const bool use_start = start_in && (!end_in || start_length > end_length);
  if (!use_start && !end_in) {
    return false;
  }
  t->point = use_start ? t->start_out : t->end_out;
  t->push = use_start ? t->start_push : t->end_push;
  hit = {&t->point, &t->push, use_start ? start_length : end_length};
  return true;
}

// An edge that doesn't cross the wall's line. The push is the edge's move in
// x and z, or the wall's normal when that isn't toward it; the deeper wall end
// along it wins.
bool EdgeBesideWall(Guest& g, WallQuery* query, Shape* current, uint32_t edge, const Vector& a,
                    const Vector& b, float a_dx, float a_dz, float b_dx, float b_dz,
                    EdgeTemporaries* t, EdgeHit& hit) {
  constexpr float kFaceOffset = 4.8f;  // 0x820068A4
  const Vector& normal = query->wall_normal;
  const Vector& start = query->wall_start;
  const Vector& end = query->wall_end;
  bool start_in, end_in;
  WallEndsInside(g, query, current, start_in, end_in);
  if (!start_in || !end_in) {
    return false;
  }
  t->start_back.w = kOne;
  t->end_back.w = kOne;
  t->offset.w = kOne;
  if (FaceTowardWall(g, query, current, edge) == nullptr) {
    return false;
  }
  t->push.x = b_dx + a_dx;
  t->push.z = b_dz + a_dz;
  t->push.y = 0.0f;
  t->push.w = kOne;
  if (Dot3(g, t->push, t->push) == 0.0f) {
    return false;
  }
  t->push = Normalized(g, t->push);
  t->push.w = kOne;
  if (!(Dot3(g, t->push, normal) > 0.0f)) {
    t->push = normal;
  }
  const float back_x = t->push.x * kFaceOffset;
  const float back_y = t->push.y * kFaceOffset;
  const float back_z = t->push.z * kFaceOffset;
  t->end_back = Vector{back_x, back_y, back_z, kOne};
  t->start_back.x = start.x - back_x;
  t->start_back.y = start.y - back_y;
  t->start_back.z = start.z - back_z;
  const bool start_crosses = SegmentsIntersect2D(a, b, start, t->start_back, &t->start_back);
  t->start_back.y = start.y;
  t->end_back.x = end.x - t->end_back.x;
  t->end_back.y = end.y - t->end_back.y;
  t->end_back.z = end.z - t->end_back.z;
  t->end_back.w = kOne;
  const bool end_crosses = SegmentsIntersect2D(a, b, end, t->end_back, &t->end_back);
  t->end_back.y = end.y;
  auto depth_of = [&](const Vector& wall_end, const Vector& crossing) {
    t->offset.x = wall_end.x - crossing.x;
    t->offset.y = wall_end.y - crossing.y;
    t->offset.z = wall_end.z - crossing.z;
    t->offset.w = kOne;
    return Dot3(g, t->offset, t->push);
  };
  if (start_crosses && end_crosses) {
    const float start_depth = depth_of(start, t->start_back);
    const float end_depth = depth_of(end, t->end_back);
    const bool use_end = start_depth < end_depth;
    t->point = use_end ? t->end_back : t->start_back;
    hit = {&t->point, &t->push, double(use_end ? end_depth : start_depth)};
    return true;
  }
  if (start_crosses) {
    const float depth = depth_of(start, t->start_back);
    t->point = t->start_back;
    hit = {&t->point, &t->push, double(depth)};
    return true;
  }
  if (end_crosses) {
    const float depth = depth_of(end, t->end_back);
    t->point = t->end_back;
    hit = {&t->point, &t->push, double(depth)};
    return true;
  }
  return false;
}

// WallQuery::EdgesAcrossWall: skips edges 1, 3, 9 and 10.
bool EdgesAcrossWall(Guest& g, WallQuery* query) {
  GuestFrame<EdgeTemporaries> t(g, 944);
  Shape* previous = At<Shape>(game::CollisionShapePrevious(g, query->shape));
  Shape* current = game::CollisionShapeCurrent(g, query->shape);
  ScalarMode(g);
  t->start_out.w = kOne;
  t->end_out.w = kOne;
  t->start_push.w = kOne;
  t->end_push.w = kOne;
  t->point.w = kOne;
  t->push.w = kOne;
  bool any = false;
  for (uint32_t edge = 0; edge < g.CallVirtual(current, game::kShapeEdgeCount); edge++) {
    ScalarMode(g);
    if (edge == 1 || edge == 3 || edge == 9 || edge == 10) {
      continue;
    }
    const uint32_t first = g.CallVirtual(current, game::kShapeEdgeStart, edge);
    const uint32_t second = g.CallVirtual(current, game::kShapeEdgeEnd, edge);
    const Vector& was_a = *At<Vector>(g.CallVirtual(previous, game::kShapeCorner, first));
    const Vector& was_b = *At<Vector>(g.CallVirtual(previous, game::kShapeCorner, second));
    const Vector& a = *At<Vector>(g.CallVirtual(current, game::kShapeCorner, first));
    const Vector& b = *At<Vector>(g.CallVirtual(current, game::kShapeCorner, second));
    ScalarMode(g);

    const Vector& normal = query->wall_normal;
    const float was_a_out = Dot3(g, normal, was_a);
    const float was_b_out = Dot3(g, normal, was_b);
    const float a_out = Dot3(g, normal, a);
    const float b_out = Dot3(g, normal, b);
    const float distance = query->wall_distance;
    if (distance < was_a_out && distance < was_b_out && distance < a_out) {
      continue;  // Beyond the wall all along.
    }
    const float a_move = a_out - was_a_out;
    const float b_move = b_out - was_b_out;
    if (a_move > 0.0f && b_move > 0.0f) {
      continue;  // Moving away from it.
    }
    const float a_dx = a.x - was_a.x;
    const float a_dz = a.z - was_a.z;
    const float b_dx = b.x - was_b.x;
    const float b_dz = b.z - was_b.z;
    EdgeHit hit;
    const bool found =
        SegmentsIntersect2D(a, b, query->wall_start, query->wall_end, &t->point)
            ? EdgeCrossesWall(g, query, current, edge, a, b, a_out, b_out, was_a_out, was_b_out, a_move, b_move, t.get(), hit)
            : EdgeBesideWall(g, query, current, edge, a, b, a_dx, a_dz, b_dx, b_dz, t.get(), hit);
    if (!found || !(hit.depth > 0.0)) {
      continue;
    }
    query->hit_point = *hit.point;
    query->hit_point.y = (b.y + a.y) * kHalf;
    query->hit_normal = normal;
    query->hit_push = *hit.push;
    query->hit_depth = float(hit.depth);
    query->hit_depth_again = float(hit.depth);
    query->hit_key = query->walls_tested;
    AddHit(g, query, kWallSurface);
    ScalarMode(g);
    any = true;
  }
  ScalarMode(g);
  return any;
}

// WallQuery::TestCell: only the first 128 tested walls are remembered.
void TestCell(Guest& g, WallQuery* query, const TrackMesh* mesh, TrackCell cell) {
  // The original's frame: the stack below stays where the game had it.
  guest::StackFrame frame(g.ctx, 256);
  const uint16_t section_number = uint16_t(int16_t(cell.section));
  const TrackSection* section = Section(mesh, int16_t(cell.section));
  const TrackSlice* slice = section->Slice(int16_t(cell.slice));
  game::CollisionShapePrevious(g, query->shape);  // CollisionShape::Previous (not used)
  game::CollisionShapeCurrent(g, query->shape);  // Not used.
  ScalarMode(g);
  const uint32_t first_wall = slice->first_wall;
  const uint32_t wall_count = slice->wall_count;
  for (uint32_t w = 0; w < wall_count; w++) {
    const TrackWall* wall = section->Wall(first_wall + w);
    const uint32_t listed = std::min<uint32_t>(query->walls_tested, WallQuery::kMaxWalls);
    const uint16_t start = wall->vertices[0];
    const uint16_t end = wall->vertices[1];
    if (wall->kind != 0 && IgnoresWall(wall->kind, query->shape->shape->unknown_112)) {
      continue;
    }
    bool tested = false;
    for (uint32_t i = 0; i < listed; i++) {
      const TestedWall& other = query->walls[i];
      if (other.section == section_number && other.vertices[0] == start && other.vertices[1] == end) {
        tested = true;
        break;
      }
    }
    if (tested) {
      continue;
    }
    if (query->walls_tested < WallQuery::kMaxWalls) {
      TestedWall& entry = query->walls[query->walls_tested];
      entry.section = section_number;
      entry.vertices[0] = start;
      entry.vertices[1] = end;
      query->walls_tested = query->walls_tested + 1;
    }
    const TrackVertex& a = *section->Vertex(start);
    const TrackVertex& b = *section->Vertex(end);
    query->wall_start.x = float(a.x);
    query->wall_start.y = float(a.y);
    query->wall_start.z = float(a.z);
    query->wall_end.x = float(b.x);
    query->wall_end.y = float(b.y);
    query->wall_end.z = float(b.z);
    if (Direction(g, &query->wall_direction, &query->wall_start, &query->wall_end) == 0.0) {
      continue;
    }
    query->wall_direction.w = 1.0f;
    query->wall_direction_negated.x = query->wall_direction.x * -1.0f;
    query->wall_direction_negated.y = query->wall_direction.y * -1.0f;
    query->wall_direction_negated.z = query->wall_direction.z * -1.0f;
    query->wall_normal = CrossProduct(g, *At<Vector>(kWallUp), query->wall_direction);
    query->wall_normal.w = 1.0f;
    query->wall_start_along = Dot3(g, query->wall_direction, query->wall_start);
    query->wall_end_along = Dot3(g, query->wall_direction, query->wall_end);
    query->wall_distance = Dot3(g, query->wall_normal, query->wall_end);
    if (!CornersThroughWall(g, query)) {
      EdgesAcrossWall(g, query);
    }
  }
}

// TrackCollision::QueryWalls
void QueryWalls(Guest& g, WallQuery* query, const TrackMesh* mesh) {
  guest::StackFrame frame(g.ctx, 128);  // As TestCell's.
  query->walls_tested = 0;
  GatherCells(g, query, mesh);
  for (int32_t i = 0; i < query->cell_count; i++) {
    TestCell(g, query, mesh, *Element<TrackCell>(AddressOf(query->cells), uint32_t(i)));
  }
}

// TrackCollision::WallHits: the collision world's first query.
int32_t WallHits(Guest& g, CollisionHit* hits, CollisionShape* shape) {
  // On the stack: the vector library is handed its parts.
  guest::StackFrame frame(g.ctx, 1584);
  WallQuery* query = At<WallQuery>(frame.Local(80));
  query->wall_start.w = 0.0f;
  query->wall_end.w = 0.0f;
  query->hit_point.w = 1.0f;
  query->hit_normal.w = 1.0f;
  query->hit_push.w = 1.0f;
  query->wall_direction.w = 1.0f;
  query->wall_direction_negated.w = 1.0f;
  query->wall_normal.w = 1.0f;
  game::CollisionShapeUpdateBounds(shape);
  ScalarMode(g);
  query->hits = hits;
  query->shape = shape;
  hits->time = 2.0f;
  query->time = 2.0f;
  query->hit_count = 0;
  QueryWalls(g, query, Mesh());
  return query->hit_count;
}

// --- The ground queries ---

// The world's up vector.
constexpr uint32_t kGroundUp = 0x826281D0;

// TrackCollision::Ground: reuses the last height when x and z are unchanged.
// Without a position or ground: flat, no surface.
void Ground(Guest& g, GroundResult* result, const Vector* point, RoutePosition* position) {
  const Vector* up = At<Vector>(kGroundUp);
  if (!position) {
    result->position = nullptr;
    VectorCopy(g, &result->normal, up);
    VectorCopy(g, &result->normal_again, up);
    result->depth = float(point->y);
    result->surface = GroundResult::kNoSurface;
    return;
  }
  Vector probe = *point;
  probe.y = probe.y + 0.5f;
  int32_t kind;
  if (position->point.x == point->x && position->point.z == point->z) {
    probe.y = float(position->point.y);
    kind = int16_t(position->surface_kind);
  } else {
    kind = GroundHeight(g, Mesh(), &probe, position, nullptr, &position->normal);
    position->point.x = float(probe.x);
    position->point.y = float(probe.y);
    position->point.z = float(probe.z);
  }
  if (kind > -1) {
    position->surface_kind = uint16_t(kind);
    result->position = position;
    result->normal.x = float(position->normal.x);
    result->normal.y = float(position->normal.y);
    result->normal.z = float(position->normal.z);
    VectorCopy(g, &result->normal_again, &result->normal);
    result->surface = uint32_t(kind);
    float height = probe.y;
    if (IsSlowSurface(kind)) {
      height = height + 0.005f;
    }
    result->depth = point->y - height;
  } else {
    result->position = position;
    VectorCopy(g, &result->normal, up);
    VectorCopy(g, &result->normal_again, up);
    result->depth = 0.0f;
    result->surface = GroundResult::kNoSurface;
    position->point.x = float(point->x);
    position->point.y = float(point->y);
    position->point.z = float(point->z);
  }
}

// TrackCollision::GroundCallback: the world's ground probe for the wheels.
void GroundCallback(Guest& g, GroundResult* result, const Vector* point, RoutePosition* position) {
  Ground(g, result, point, position);
  result->surface &= 0x80FFFFFF;
}

// GroundHits' frame: the ground results sit on it.
constexpr uint32_t kGroundHitsFrame = 384;
constexpr float kGroundSkin = 0.01f;  // 0x820021EC (read-only)

// A box: only the lowest corner against its track position's last height is
// tested.
int32_t BoxGroundHits(Guest& g, CollisionHit* hits, BoxShape* box, int32_t room,
                      const guest::StackFrame& frame) {
  GroundResult* ground = At<GroundResult>(frame.Local(224));
  // Corner kOrder[i] pairs with track position i.
  constexpr uint32_t kOrder[4] = {0, 2, 1, 3};
  auto lower_corner = [&](uint32_t i) { return game::BoxLowerCorner(box, i); };
  auto track_position = [&](uint32_t i) { return At<RoutePosition>(g.CallVirtual(box, game::kShapeTrackPosition, i)); };
  float lowest = 0.0f;
  uint32_t lowest_place = 0;
  for (uint32_t place = 0; place < 4; place++) {
    const Vector* corner = lower_corner(kOrder[place]);
    const RoutePosition* position = track_position(place);
    ScalarMode(g);
    const float above = corner->y - position->point.y;
    if (place == 0 || lowest > above) {
      lowest = above;
      lowest_place = place;
    }
  }
  ground->normal.w = 0.0f;
  ground->normal_again.w = 0.0f;
  const Vector* corner = lower_corner(kOrder[lowest_place]);
  track_position(lowest_place);
  ScalarMode(g);
  if (!(lowest < 0.0f)) {
    return 0;
  }
  Ground(g, ground, corner, track_position(lowest_place));
  if (!(-ground->depth > 0.0f)) {
    return 0;
  }
  hits->key = 0;
  VectorCopy(g, &hits->normal, &ground->normal);
  VectorCopy(g, &hits->push, &ground->normal_again);
  hits->depth = kGroundSkin - ground->depth;
  VectorCopy(g, &hits->point, corner);
  hits->surface = ground->surface;
  return room > 0 ? 1 : 0;
}

// A shape of type 1: each of its corners against the ground, one hit for
// each below it (the last hit is written over once there's no more room).
// Each corner's track position is stored back.
int32_t CornerGroundHits(Guest& g, CollisionHit* hits, Shape* shape, int32_t room,
                         const guest::StackFrame& frame) {
  GroundResult* ground = At<GroundResult>(frame.Local(160));
  if (g.CallVirtual(shape, game::kShapeCornerCount) == 0) {
    return 0;
  }
  int32_t found = 0;
  CollisionHit* hit = hits;
  uint32_t corner = 0;
  do {
    ScalarMode(g);
    ground->normal.w = 0.0f;
    ground->normal_again.w = 0.0f;
    RoutePosition* position =
        At<RoutePosition>(g.CallVirtual(shape, game::kShapeTrackPosition, corner));
    const Vector* point = At<Vector>(g.CallVirtual(shape, game::kShapeCorner, corner));
    Ground(g, ground, point, position);
    ScalarMode(g);
    if (-ground->depth > 0.0f) {
      hit->key = uint32_t(found);
      VectorCopy(g, &hit->normal, &ground->normal);
      VectorCopy(g, &hit->push, &ground->normal_again);
      hit->depth = -ground->depth;
      VectorCopy(g, &hit->point, At<Vector>(g.CallVirtual(shape, game::kShapeCorner, corner)));
      ScalarMode(g);
      hit->depth = hit->depth + kGroundSkin;
      hit->surface = ground->surface;
      if (found < room) {
        found++;
        hit++;
      }
    }
    g.CallVirtual(shape, game::kShapeSetTrackPosition, corner, ground->position.address);
    corner++;
  } while (corner < g.CallVirtual(shape, game::kShapeCornerCount));
  return found;
}

// Any other shape (a sphere): flat ground at height 0 under its center, the
// world's up as the normal, no surface; a hit when the radius reaches below
// it, at the center less the radius in z.
int32_t SphereGroundHits(Guest& g, CollisionHit* hits, Shape* shape, int32_t room,
                         const guest::StackFrame& frame) {
  GroundResult* ground = At<GroundResult>(frame.Local(96));
  ground->normal.w = 0.0f;
  ground->normal_again.w = 0.0f;
  const Vector* center = &shape->center;
  ground->position = nullptr;
  const Vector* up = At<Vector>(kGroundUp);
  VectorCopy(g, &ground->normal, up);
  VectorCopy(g, &ground->normal_again, up);
  ground->depth = center->y;
  ground->surface = GroundResult::kNoSurface;
  const float depth = float(shape->radius) - ground->depth;
  if (!(depth > 0.0f)) {
    return 0;
  }
  hits->key = 0;
  VectorCopy(g, &hits->normal, &ground->normal);
  VectorCopy(g, &hits->push, &ground->normal_again);
  hits->depth = depth + kGroundSkin;
  VectorCopy(g, &hits->point, &shape->center);
  hits->point.z = hits->point.z - float(shape->radius);
  hits->surface = ground->surface;
  return room > 0 ? 1 : 0;
}

// TrackCollision::GroundHits: the collision world's second query, by the
// shape's type.
int32_t GroundHits(Guest& g, CollisionHit* hits, Shape* shape) {
  constexpr uint32_t kCornersType = 1;
  guest::StackFrame frame(g.ctx, kGroundHitsFrame);
  const int32_t room = int32_t(game::TheCollisionWorld()->query_capacity);  // CollisionWorld's hit room
  ScalarMode(g);
  hits->depth = 0.0f;
  const uint32_t type = g.CallVirtual(shape, game::kShapeType);
  ScalarMode(g);
  if (type == kCornersType) {
    return CornerGroundHits(g, hits, shape, room, frame);
  }
  if (type == game::kBoxType) {
    return BoxGroundHits(g, hits, reinterpret_cast<BoxShape*>(shape), room, frame);
  }
  return SphereGroundHits(g, hits, shape, room, frame);
}

// --- The race ---

int32_t RacerCount() { return game::RaceRacerCount(); }


// Racers::CarsCollide: a car's 0x8 marks it not to collide.
bool CarsCollide(const Racers* racers) {
  const int32_t count = int32_t(racers->unknown_444768[0]);
  if (count == 1) {
    return false;
  }
  for (int32_t i = 0; i < count; i++) {
    const game::RacerRecord* record = Element<game::RacerRecord>(AddressOf(racers->records), uint32_t(i));
    if (record->car.unknown_3888 & 0x8) {
      return false;
    }
  }
  return true;
}

constexpr uint32_t kTickStep = 0x825F3204;  // The world's step (1/30 s).

// A step of 0.0 doesn't solve the cars against each other.
void UpdateWorld(Guest& g, float step) {
  game::CollisionWorldUpdate(g, double(step));
  ScalarMode(g);
}

float ContactStrength(Guest& g, uint32_t contact) {
  g.Call(sub_820B8B98, contact);  // Contact::Strength
  ScalarMode(g);
  return float(g.ctx.f1.f64);
}

// TrackCollision::Tick: a landing needs 10 or more ticks with no wheel down.
void Tick(Guest& g) {
  const Racers* racers = &RaceTrack()->racers;
  float step = *At<f32_be>(kTickStep);
  if (Mesh()->state != TrackMesh::kLoaded || CourseRoute()->state != TrackMesh::kLoaded) {
    return;
  }
  if (!CarsCollide(racers)) {
    step = 0.0f;
  }
  UpdateWorld(g, step);
  for (int32_t i = 0; i < RacerCount(); i++) {
    const game::RaceRacers* manager = At<game::RaceRacers>(*At<u32_be>(game::kRaceRacers));
    const game::RaceRacer* racer = manager->racers[i];
    Vehicle* vehicle = game::VehicleGet(racer->vehicle);
    game::VehicleTrackState& state = vehicle->track_state;
    uint32_t contact = vehicle->dynamics.collision_object->contacts;
    vehicle->contact_flags = 0;
    while (contact != 0) {
      if ((AddressOf(game::ContactObject(At<game::Contact>(contact)))) != 0) {  // Contact::Object
        vehicle->contact_flags |= Vehicle::kTouchedObject;
      } else {
        AddressOf(game::ContactOtherObject(At<game::Contact>(contact)));
        vehicle->contact_flags |= Vehicle::kTouchedTrack;
        state.track_contact_strength = ContactStrength(g, contact);
      }
      contact = AddressOf(game::ContactNext(At<game::Contact>(contact), -1));  // Contact::Next
    }
    if (vehicle->dynamics.wheels_down == 0) {
      state.air_ticks = state.air_ticks + 1;
    } else {
      if (int32_t(state.air_ticks) >= 10) {
        vehicle->contact_flags |= Vehicle::kLanded;
        state.landing_air_ticks = state.air_ticks;
      }
      state.air_ticks = 0;
    }
  }
}

void SetSurface(Guest& g, Guest::Function* setter, uint32_t surface, float value) {
  g.ctx.f1.f64 = value;
  g.Call(setter, 0u, surface);  // r3 isn't read.
  ScalarMode(g);
}

constexpr uint32_t kSurfaceA = 0x02000000;
constexpr uint32_t kSurfaceB = 0x01000000;
constexpr uint32_t kSurfaceC = 0x04000000;


constexpr uint32_t kTrackBlock = 0x826B5808;  // 4 bytes, use unknown.

// By course index.
struct CourseAssets {
  u32_be mesh;
  u32_be route;
};
struct CourseEntry {
  u32_be unknown_0;
  ptr<CourseAssets> assets;
};
constexpr uint32_t kCourseEntries = 0x825F2E40;

// TrackCollision::Load: once per race.
void Load(Guest& g) {
  const uint32_t block = g.Call(sub_8258C000, 4u);  // operator new
  if (block != 0) {
    *At<u32_be>(block) = 0;
  }
  *At<u32_be>(kTrackBlock) = block;
  game::CollisionWorldSetup(g);
  ScalarMode(g);
  *At<u32_be>(*At<u32_be>(kTrackBlock)) = 4;
  const RaceData* race = RaceTrack();
  const int32_t layout = race->course;
  const int32_t course =
      (layout == 8 || layout == 9 || layout == 10) ? CourseIndex(1, 0) : CourseIndex(0, race->course_variant);
  TrackMesh* mesh = Mesh();
  Route* route = CourseRoute();
  FreeMesh(g, mesh);
  FreeRoute(g, route);
  PrepareMesh(g, mesh);
  PrepareRoute(route);
  const CourseAssets* assets = Element<CourseEntry>(kCourseEntries, uint32_t(course))->assets;
  LoadMesh(g, mesh, assets->mesh);
  LoadRoute(g, route, assets->route);
}

// TrackCollision::Unload
void Unload(Guest& g, uint32_t world) {
  game::CollisionWorldDestroy(g);  // CollisionWorld::Clear
  FreeMesh(g, Mesh());
  FreeRoute(g, CourseRoute());
  g.Call(sub_8258C868, *At<u32_be>(kTrackBlock));  // operator delete
}

}  // namespace

#define SBX_TRACK_COLLISION_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                     \
  if (!On()) {                             \
    __imp__##name(ctx, base);              \
    return;                                \
  }                                        \
  Guest g(ctx, base);                      \
  ScalarMode(g);

// --- The files ---

namespace game {

int32_t CourseIndex(int32_t place, int32_t variant) { return place * 3 + variant; }

// TrackCollision::ResetWorld
void TrackCollisionResetWorld(Guest& g) {
  game::CollisionWorldReset(g);
  for (uint32_t surface : {kSurfaceA, kSurfaceB, kSurfaceC}) {
    SetSurface(g, sub_820BC1F0, surface, 0.0f);
  }
  SetSurface(g, sub_820BC238, kSurfaceA, 0.0f);
  SetSurface(g, sub_820BC238, kSurfaceB, 1.0f);
  SetSurface(g, sub_820BC238, kSurfaceC, 1.0f);
  SetSurface(g, sub_820BC160, kSurfaceA, 0.0f);
  SetSurface(g, sub_820BC160, kSurfaceB, 0.5f);
  SetSurface(g, sub_820BC160, kSurfaceC, 0.25f);
  for (uint32_t surface : {kSurfaceA, kSurfaceB, kSurfaceC}) {
    SetSurface(g, sub_820BC1A8, surface, 0.0f);
  }
}

void TrackCollisionLoad(Guest& g) { ::Load(g); }
void TrackCollisionTick(Guest& g) { ::Tick(g); }
void TrackCollisionUnload(Guest& g, uint32_t world) { ::Unload(g, world); }
void RoutePositionInit(Guest& g, RoutePosition* position) { ::InitPosition(g, position); }
void RoutePositionUpdate(Guest& g, RoutePosition* position) { ::UpdatePosition(g, position); }

}  // namespace game

// TrackMesh::InitScratch
extern "C" REX_FUNC(sub_820F6778) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6778)
  ctx.r3.u64 = InitScratch(g, At<TrackMeshScratch>(ctx.r3.u32));
}

// TrackMesh::Prepare
extern "C" REX_FUNC(sub_820F67C8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F67C8)
  PrepareMesh(g, At<TrackMesh>(ctx.r3.u32));
}

// TrackMesh::Free
extern "C" REX_FUNC(sub_820F6820) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6820)
  FreeMesh(g, At<TrackMesh>(ctx.r3.u32));
}

// TrackMesh::OnLoaded: r6 is the mesh.
extern "C" REX_FUNC(sub_820F6890) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6890)
  MeshOnLoaded(At<TrackMesh>(ctx.r6.u32));
}

// TrackMesh::Load
extern "C" REX_FUNC(sub_820F7680) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7680)
  LoadMesh(g, At<TrackMesh>(ctx.r3.u32), ctx.r4.u32);
}

// TrackRoute::Prepare
extern "C" REX_FUNC(sub_820F84E0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F84E0)
  PrepareRoute(At<Route>(ctx.r3.u32));
}

// TrackRoute::Free
extern "C" REX_FUNC(sub_820F84F8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F84F8)
  FreeRoute(g, At<Route>(ctx.r3.u32));
}

// TrackRoute::OnLoaded: r6 is the route.
extern "C" REX_FUNC(sub_820F8F30) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F8F30)
  RouteOnLoaded(At<Route>(ctx.r6.u32));
}

// TrackRoute::Load
extern "C" REX_FUNC(sub_820F9D08) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F9D08)
  LoadRoute(g, At<Route>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = 0;
}

// TrackCollision::Load
extern "C" REX_FUNC(sub_820FF4B8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FF4B8)
  Load(g);
}

// TrackCollision::Unload
extern "C" REX_FUNC(sub_820FF100) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FF100)
  Unload(g, ctx.r3.u32);
}

// --- The cells ---

// TrackMesh::SliceKind
extern "C" REX_FUNC(sub_820F68E8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F68E8)
  ctx.r3.u64 = SliceKind(At<TrackMesh>(ctx.r3.u32), At<RoutePosition>(ctx.r4.u32));
}

// TrackMesh::SliceContains
extern "C" REX_FUNC(sub_820F6918) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6918)
  ctx.r3.u64 = SliceContains(At<TrackSlice>(ctx.r3.u32), At<TrackOutlinePoint>(ctx.r4.u32),
                             *At<Vector>(ctx.r5.u32));
}

// TrackMesh::FindSlice
extern "C" REX_FUNC(sub_820F6AC8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6AC8)
  ctx.r3.s64 = FindSlice(At<TrackSection>(ctx.r3.u32), ctx.r4.s32, *At<Vector>(ctx.r5.u32));
}

// TrackPosition::CrossSection
extern "C" REX_FUNC(sub_820F7090) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7090)
  ctx.r3.u64 = CrossSection(At<RoutePosition>(ctx.r3.u32), At<TrackMesh>(ctx.r4.u32), *At<Vector>(ctx.r5.u32));
}

// TrackPosition::FindCell
extern "C" REX_FUNC(sub_820F7F70) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7F70)
  ctx.r3.s64 = FindCell(g, At<TrackMesh>(ctx.r3.u32), At<RoutePosition>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// TrackPosition::Update
extern "C" REX_FUNC(sub_820F8350) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F8350)
  UpdatePosition(g, At<RoutePosition>(ctx.r3.u32));
}

// TrackPosition::Init
extern "C" REX_FUNC(sub_820F8458) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F8458)
  InitPosition(g, At<RoutePosition>(ctx.r3.u32));
}

// --- The ground ---

// TrackMesh::TriangleInSlice
extern "C" REX_FUNC(sub_820F71D8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F71D8)
  ctx.r3.s64 = TriangleInSlice(At<TrackSection>(ctx.r3.u32), ctx.r4.s32, *At<Vector>(ctx.r5.u32),
                               ctx.r6.s32 == 1);
}

// TrackMesh::TriangleNormal: r6, r7, r8 are the places of b, a, c.
extern "C" REX_FUNC(sub_820F7348) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7348)
  *At<Vector>(ctx.r3.u32) = TriangleNormal(g, At<TrackSection>(ctx.r4.u32), At<TrackTriangle>(ctx.r5.u32),
                                           ctx.r6.s32, ctx.r7.s32, ctx.r8.s32);
}

// TrackMesh::QuadHeight
extern "C" REX_FUNC(sub_820F7470) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7470)
  ctx.f1.f64 = QuadHeight(g, *At<Vector>(ctx.r3.u32), At<TrackSection>(ctx.r4.u32),
                          At<TrackTriangle>(ctx.r5.u32), *At<Vector>(ctx.r6.u32));
}

// TrackMesh::ColorAt
extern "C" REX_FUNC(sub_820F6CF8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6CF8)
  ColorAt(At<Vector>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), At<TrackTriangle>(ctx.r5.u32),
          At<TrackVertex>(ctx.r6.u32), At<u16_be>(ctx.r7.u32));
}

// TrackMesh::FindTriangle
extern "C" REX_FUNC(sub_820F76F8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F76F8)
  ptr<TrackSection>* out_section = At<ptr<TrackSection>>(ctx.r4.u32);
  ptr<TrackTriangle>* out_triangle = At<ptr<TrackTriangle>>(ctx.r5.u32);
  TrackSection* section = *out_section;
  TrackTriangle* triangle = *out_triangle;
  ctx.r3.s64 = FindTriangle(At<TrackMesh>(ctx.r3.u32), &section, &triangle, *At<Vector>(ctx.r6.u32),
                            *At<RoutePosition>(ctx.r7.u32));
  *out_section = section;
  *out_triangle = triangle;
}

// TrackMesh::GroundHeight
extern "C" REX_FUNC(sub_820F7980) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7980)
  ctx.r3.s64 = GroundHeight(g, At<TrackMesh>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<RoutePosition>(ctx.r5.u32),
                            At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

// TrackCollision::Ground
extern "C" REX_FUNC(sub_820FEA48) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FEA48)
  Ground(g, At<GroundResult>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<RoutePosition>(ctx.r5.u32));
  ctx.r3.u64 = 1;
}

// TrackCollision::GroundCallback: the world's +8.
extern "C" REX_FUNC(sub_820FEC00) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FEC00)
  GroundCallback(g, At<GroundResult>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<RoutePosition>(ctx.r5.u32));
  ctx.r3.u64 = 1;
}

// TrackCollision::GroundHits: r3 the hits, r4 the shape.
extern "C" REX_FUNC(sub_820FED20) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FED20)
  ctx.r3.s64 = GroundHits(g, At<CollisionHit>(ctx.r3.u32), At<Shape>(ctx.r4.u32));
}

// --- The walls ---

// WallQuery::AddCell
extern "C" REX_FUNC(sub_820FBFE0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FBFE0)
  ctx.r3.u64 = AddCell(At<WallQuery>(ctx.r3.u32), Cell(uint16_t(ctx.r4.u32 >> 16), uint16_t(ctx.r4.u32)));
}

// WallQuery::GatherCells
extern "C" REX_FUNC(sub_820FC058) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC058)
  ctx.r3.s64 = GatherCells(g, At<WallQuery>(ctx.r3.u32), At<TrackMesh>(ctx.r4.u32));
}

// WallQuery::AddHit
extern "C" REX_FUNC(sub_820FC1B0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC1B0)
  ctx.r3.u64 = AddHit(g, At<WallQuery>(ctx.r3.u32), ctx.r4.u32);
}

// WallQuery::EdgesAcrossWall
extern "C" REX_FUNC(sub_820FC7D0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC7D0)
  ctx.r3.u64 = EdgesAcrossWall(g, At<WallQuery>(ctx.r3.u32));
}

// WallQuery::CornersThroughWall
extern "C" REX_FUNC(sub_820FC298) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC298)
  ctx.r3.u64 = CornersThroughWall(g, At<WallQuery>(ctx.r3.u32));
}

// Segments::Intersect2D: r3 points to four point pointers.
extern "C" REX_FUNC(sub_820FC528) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC528)
  const ptr<Vector>* points = At<ptr<Vector>>(ctx.r3.u32);
  ctx.r3.u64 = SegmentsIntersect2D(*points[0], *points[1], *points[2], *points[3], At<Vector>(ctx.r4.u32));
}

// WallQuery::ModeSkips
extern "C" REX_FUNC(sub_820FC740) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FC740)
  ctx.r3.u64 = ModeSkips(*At<u32_be>(ctx.r3.u32));
}

// WallQuery::IgnoresWall: both arguments by address.
extern "C" REX_FUNC(sub_820FD5A8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FD5A8)
  ctx.r3.u64 = IgnoresWall(*At<u16_be>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// WallQuery::TestCell
extern "C" REX_FUNC(sub_820FD9F8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FD9F8)
  TestCell(g, At<WallQuery>(ctx.r3.u32), At<TrackMesh>(ctx.r4.u32),
           Cell(uint16_t(ctx.r5.u32 >> 16), uint16_t(ctx.r5.u32)));
}

// TrackCollision::QueryWalls
extern "C" REX_FUNC(sub_820FDD00) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FDD00)
  QueryWalls(g, At<WallQuery>(ctx.r3.u32), At<TrackMesh>(ctx.r4.u32));
}

// TrackCollision::WallHits
extern "C" REX_FUNC(sub_820FF300) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FF300)
  ctx.r3.s64 = WallHits(g, At<CollisionHit>(ctx.r3.u32), At<CollisionShape>(ctx.r4.u32));
}

// --- The race ---

// TrackCollision::ResetWorld
extern "C" REX_FUNC(sub_820FEC48) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FEC48)
  TrackCollisionResetWorld(g);
}

// Racers::CarsCollide
extern "C" REX_FUNC(sub_820FF148) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FF148)
  ctx.r3.u64 = CarsCollide(At<Racers>(ctx.r3.u32));
}

// TrackCollision::Tick
extern "C" REX_FUNC(sub_820FF1A0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820FF1A0)
  Tick(g);
}

// Race::RacerCount
extern "C" REX_FUNC(sub_8216E4A0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_8216E4A0)
  ctx.r3.s64 = RacerCount();
}

// Course index: r3 * 3 + r4.
extern "C" REX_FUNC(sub_8228C478) {
  SBX_TRACK_COLLISION_FALLBACK(sub_8228C478)
  ctx.r3.s64 = CourseIndex(ctx.r3.s32, ctx.r4.s32);
}

// TrackSection::Outcode: r3 the mesh, r4 the point, r5 the section (its halfword).
extern "C" REX_FUNC(sub_820F7C50) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7C50)
  ctx.r3.u64 = SectionOutcode(At<TrackMesh>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), int16_t(ctx.r5.u32));
}

// TrackSection::NearestSlice: r3 the section, r4 the point, r5 the nearest distance.
extern "C" REX_FUNC(sub_820F6B68) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F6B68)
  ctx.r3.s64 = NearestSlice(At<TrackSection>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}

// TrackPosition::SearchNearest and Search: r3 the position, r4 the point, r5 the mesh.
extern "C" REX_FUNC(sub_820F7D10) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7D10)
  ctx.r3.u64 = SearchNearest(At<RoutePosition>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), At<TrackMesh>(ctx.r5.u32));
}

extern "C" REX_FUNC(sub_820F7DC8) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F7DC8)
  ctx.r3.u64 = Search(At<RoutePosition>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), At<TrackMesh>(ctx.r5.u32));
}

// TrackRoute::SlicePointAtIndex: r3 out (x, y, z), r4 which point, r5 a
// linear route index (TrackRoute::SlicePoint at its place).
extern "C" REX_FUNC(sub_820F9CB0) {
  SBX_TRACK_COLLISION_FALLBACK(sub_820F9CB0)
  const game::track_route::Place place = game::track_route::FromIndex(ctx.r5.s32);
  game::track_route::SlicePoint(g, At<game::track_route::Point3>(ctx.r3.u32), ctx.r4.u32,
                                uint16_t(int16_t(place.section)), int16_t(place.slice));
}
