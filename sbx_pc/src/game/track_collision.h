// The course's collision mesh, the ground and wall queries over it, and the
// hit records they write for the collision world.
//
// One mesh file per course. A section is a stretch of road; its slices are
// cells along it, each a 3- or 4-point outline with ground triangles/quads
// and walls. RoutePosition (game/vehicle.h) keeps a car's or wheel's cell
// from tick to tick.

#pragma once

#include "game/collision.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/race_setup.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// --- The collision mesh ---

struct TrackVertex {
  f32_be x, y, z;
};
GUEST_SIZE(TrackVertex, 12);

// On the ground plane.
struct TrackOutlinePoint {
  f32_be x, z;
};
GUEST_SIZE(TrackOutlinePoint, 8);

// From one of a section's slices into another section's slice.
struct TrackLink {
  u16_be from_slice;  // 0xFFFF: not used.
  u16_be section;
  u16_be slice;
};
GUEST_SIZE(TrackLink, 6);

struct TrackSlice {
  u16_be triangle_count;
  u16_be first_triangle;
  u16_be wall_count;
  u16_be first_wall;
  uint8_t unknown_8[4];
  u16_be corners[4];  // Points of the section's outline; the fourth 0xFFFF for three.
  f32_be height;      // The outline's height (a point counts within 1000.0 of it).
  u16_be kind;        // 30, 31, 32: a track position's flags 2, 4, 8.
  uint8_t unknown_26[2];
};
GUEST_SIZE(TrackSlice, 28);
GUEST_OFFSET(TrackSlice, corners, 12);
GUEST_OFFSET(TrackSlice, height, 20);
GUEST_OFFSET(TrackSlice, kind, 24);

// Ground triangle, or a quad with a fourth vertex.
struct TrackTriangle {
  static constexpr uint16_t kNoVertex = 0xFFFF;

  u16_be vertices[4];  // The fourth kNoVertex for a triangle.
  uint8_t unknown_8;
  uint8_t surface_kind;  // 9 and up count as 0, except 20 (as 4).
  u16_be flags;          // Bit 0: a quad with its own height (two planes).
};
GUEST_SIZE(TrackTriangle, 12);
GUEST_OFFSET(TrackTriangle, surface_kind, 9);
GUEST_OFFSET(TrackTriangle, flags, 10);

// An upright segment between two of the section's vertices.
struct TrackWall {
  u16_be vertices[2];
  u16_be kind;  // 0 for every race; others only for some (WallQuery::IgnoresWall).
  uint8_t unknown_6[2];
};
GUEST_SIZE(TrackWall, 8);
GUEST_OFFSET(TrackWall, kind, 4);

// Its tables are at offsets from the section.
struct TrackSection {
  static constexpr int kLinks = 6;

  u16_be slice_count;
  u16_be outline;  // Offset of its outline's points.
  TrackLink links[kLinks];
  f32_be half_height;  // Its bounds.
  f32_be center_y;
  f32_be min_x;
  f32_be min_z;
  f32_be max_x;
  f32_be max_z;
  u32_be vertices;
  u32_be colors;     // 16-bit, 5 bits per channel, one per vertex.
  u32_be slices;
  u32_be triangles;
  u32_be walls;

  uint32_t Address() const { return guest::AddressOf(this); }
  TrackOutlinePoint* OutlinePoint(uint32_t i) const {
    return guest::Element<TrackOutlinePoint>(Address() + outline, i);
  }
  TrackVertex* Vertices() const { return guest::At<TrackVertex>(Address() + vertices); }
  u16_be* Colors() const { return guest::At<u16_be>(Address() + colors); }
  TrackVertex* Vertex(uint32_t i) const { return guest::Element<TrackVertex>(Address() + vertices, i); }
  TrackSlice* Slice(int32_t i) const { return guest::Element<TrackSlice>(Address() + slices, uint32_t(i)); }
  TrackTriangle* Triangle(int32_t i) const {
    return guest::Element<TrackTriangle>(Address() + triangles, uint32_t(i));
  }
  TrackWall* Wall(uint32_t i) const { return guest::Element<TrackWall>(Address() + walls, i); }
};
GUEST_SIZE(TrackSection, 84);
GUEST_OFFSET(TrackSection, links, 4);
GUEST_OFFSET(TrackSection, half_height, 40);
GUEST_OFFSET(TrackSection, vertices, 64);
GUEST_OFFSET(TrackSection, slices, 72);
GUEST_OFFSET(TrackSection, walls, 80);

// Its offsets become pointers when loaded.
struct TrackMeshFile {
  u32_be section_count;
  u32_be sections;  // A table of section pointers.

  TrackSection* Section(int32_t i) const {
    return *guest::Element<ptr<TrackSection>>(sections, uint32_t(i));
  }
};
GUEST_SIZE(TrackMeshFile, 8);

// Given to the mesh when it's prepared; never read here.
struct TrackMeshScratch {
  u32_be unknown_0;
  u32_be block;  // 8 KB.
};
GUEST_SIZE(TrackMeshScratch, 8);

struct TrackMesh {
  enum State : uint32_t { kFreed = 0, kLoading = 1, kLoaded = 2 };

  ptr<TrackMeshScratch> scratch;
  ptr<TrackMeshFile> file;
  u32_be state;
};
GUEST_SIZE(TrackMesh, 12);
constexpr uint32_t kTrackMesh = 0x826B57FC;

// --- The queries' records ---

// The collision world's +64 records. Not Contact (collision.h): +0 here is
// the point.
struct CollisionHit {
  Vector point;
  Vector normal;
  Vector push;   // The direction to push out along.
  f32_be depth;
  f32_be depth_again;
  u32_be surface;  // 0x01000000 a wall; the ground's surface kind.
  u32_be key;      // Hits with the same key are merged (a wall's number, 0 the ground).
  f32_be time;
  uint8_t unknown_68[12];
};
GUEST_SIZE(CollisionHit, 80);
GUEST_OFFSET(CollisionHit, depth, 48);
GUEST_OFFSET(CollisionHit, key, 60);

struct RoutePosition;

// TrackCollision::Ground's result.
struct GroundResult {
  static constexpr uint32_t kNoSurface = 0x04000000;

  f32_be depth;  // The point's height above the ground.
  uint8_t unknown_4[12];
  Vector normal;
  Vector normal_again;
  u32_be surface;  // The surface kind, or kNoSurface.
  ptr<RoutePosition> position;
};
GUEST_SIZE(GroundResult, 56);
GUEST_OFFSET(GroundResult, normal, 16);
GUEST_OFFSET(GroundResult, surface, 48);

struct TrackCell {
  i16_be section;
  i16_be slice;
};
GUEST_SIZE(TrackCell, 4);

struct TestedWall {
  u16_be section;
  u16_be vertices[2];
};
GUEST_SIZE(TestedWall, 6);

// TrackCollision::WallHits' stack record.
struct WallQuery {
  static constexpr uint32_t kMaxCells = 128;
  static constexpr uint32_t kMaxWalls = 128;

  i32_be hit_count;
  f32_be time;  // 2.0
  ptr<CollisionHit> hits;  // The collision world's.
  ptr<CollisionShape> shape;
  Vector wall_start;  // The wall being tested.
  Vector wall_end;
  Vector hit_point;   // The hit being recorded.
  Vector hit_normal;
  Vector hit_push;
  f32_be hit_depth;
  f32_be hit_depth_again;
  u32_be hit_key;  // The count of walls tested so far.
  i32_be cell_count;
  TrackCell cells[kMaxCells];
  u32_be walls_tested;
  TestedWall walls[kMaxWalls];
  uint8_t unknown_1396[12];
  Vector wall_direction;
  Vector wall_direction_negated;
  Vector wall_normal;  // Level, facing out.
  f32_be wall_start_along;  // The ends along the direction,
  f32_be wall_end_along;
  f32_be wall_distance;  // and the plane's distance along the normal.
};
GUEST_SIZE(WallQuery, 1468);
GUEST_OFFSET(WallQuery, wall_start, 16);
GUEST_OFFSET(WallQuery, hit_point, 48);
GUEST_OFFSET(WallQuery, hit_depth, 96);
GUEST_OFFSET(WallQuery, cell_count, 108);
GUEST_OFFSET(WallQuery, walls_tested, 624);
GUEST_OFFSET(WallQuery, wall_direction, 1408);
GUEST_OFFSET(WallQuery, wall_normal, 1440);
GUEST_OFFSET(WallQuery, wall_start_along, 1456);

constexpr uint32_t kRaceDataHolder = 0x826B580C;  // Holds the race data's address.

int32_t CourseIndex(int32_t place, int32_t variant);
void TrackCollisionResetWorld(guest::Guest& g);
// TrackCollision::Load, Tick and Unload (sub_820FF4B8, sub_820FF1A0, sub_820FF100)
void TrackCollisionLoad(guest::Guest& g);
void TrackCollisionTick(guest::Guest& g);
void TrackCollisionUnload(guest::Guest& g, uint32_t world);
// TrackPosition::Init and Update (sub_820F8458, sub_820F8350)
void RoutePositionInit(guest::Guest& g, RoutePosition* position);
void RoutePositionUpdate(guest::Guest& g, RoutePosition* position);

}  // namespace game
