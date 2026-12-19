// Collision shapes and the box-box pair test.
//
// Each collision object (game/physics.h) has a shape record: its local shape
// plus placed copies for last tick and this tick. The game only makes boxes.
// A pair is solved by a separating-face test at both placements, then up to
// 10 impacts (a corner crossing a face) and up to 3 push-outs (corners, then
// edges), each resolved by separating the objects and applying an impulse.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::ptr;
using guest::u32_be;

struct CollisionObject;  // game/physics.h

struct Shape {
  u32_be vtable;
  uint8_t unknown_4[12];
  f32_be unknown_16;  // 0.5
  f32_be unknown_20;  // 0.5
  f32_be unknown_24;  // 0.25
  f32_be unknown_28;  // 0.05
  f32_be radius;      // Bounding sphere.
  uint8_t unknown_36[12];
  Vector center;
  Vector axes[3];  // Its orientation.
  u32_be unknown_112;
};
GUEST_SIZE(Shape, 116);
GUEST_OFFSET(Shape, radius, 32);
GUEST_OFFSET(Shape, center, 48);
GUEST_OFFSET(Shape, axes, 64);
GUEST_OFFSET(Shape, unknown_112, 112);

// Shape vtable slots used here.
enum ShapeSlot : uint32_t {
  kShapeDelete = 0,          // r4 bit 0: free it.
  kShapeSetSize = 1,         // f1: a sphere's radius, a box's half size.
  kShapeSetCenter = 2,       // r4 the center.
  kShapeMoveCenter = 3,      // r4 a ScaledPose.
  kShapeType = 4,            // 2 for a box.
  kShapeClone = 5,           // r4 memory for it, or 0 for new memory.
  kShapeSetScaledFrom = 6,   // A box: r4 the other box, f1 the scale.
  kShapeSegmentHits = 7,     // r4 the SegmentHit, r5 and r6 the segment's ends.
  kShapeContains = 8,        // r4 the point.
  kShapePlace = 9,           // r4 a matrix, r5 the shape to place.
  kShapeTranslate = 10,      // r4 the offset.
  kShapeCornerCount = 11,
  kShapeCorner = 12,         // r4 the corner; returns its address.
  kShapeFaceCount = 13,
  kShapeFace = 14,           // r4 the face; returns its address.
  kShapeEdgeCount = 15,
  kShapeFaceDirection = 16,  // r4 an edge; the direction away from it.
  kShapeEdgeStart = 17,      // r4 an edge; its first corner.
  kShapeEdgeEnd = 18,        // r4 an edge; its second corner.
  kShapeSetTrackPosition = 20,  // r4 the corner, r5 its track position.
  kShapeTrackPosition = 21,     // r4 the corner; returns its track position.
  kShapeCopyCache = 22,      // r4 the box the cache comes from.
  kShapeCacheCount = 19,     // The words CopyCache copies.
};

constexpr uint32_t kBoxType = 2;

// One side of a box: the plane direction . p = distance.
struct BoxFace {
  f32_be distance;
  uint8_t unknown_4[12];
  Vector direction;  // Outward, unit length.
};
GUEST_SIZE(BoxFace, 32);
GUEST_OFFSET(BoxFace, direction, 16);

struct BoxShape {
  static constexpr uint32_t kCorners = 8;
  static constexpr uint32_t kFaces = 6;
  static constexpr uint32_t kEdges = 12;

  Shape shape;
  uint8_t unknown_116[12];
  Vector half_extents;
  Vector inverse_half_extents;
  u32_be cache[4];  // Kept by the box-box test between ticks.
  // Corner i takes the low corner's x, y, z where bit 0, 1, 2 of i is set,
  // else the high corner's: corner 0 is the high corner, 7 the low one.
  Vector corners[kCorners];
  BoxFace faces[kFaces];  // +x, +y, +z, -x, -y, -z.
};
GUEST_SIZE(BoxShape, 496);
GUEST_OFFSET(BoxShape, half_extents, 128);
GUEST_OFFSET(BoxShape, inverse_half_extents, 144);
GUEST_OFFSET(BoxShape, cache, 160);
GUEST_OFFSET(BoxShape, corners, 176);
GUEST_OFFSET(BoxShape, faces, 304);

// A body's shape record: placements for last tick and this tick, the bounds
// around both, and the motion between them.
struct CollisionShape {
  ptr<Shape> shape;     // In the body's own space.
  ptr<Shape> previous;  // World placements, last tick and this one.
  ptr<Shape> current;
  uint8_t unknown_12[4];
  Vector bounds_low;
  Vector bounds_high;
  // Previous to current placement: rows are the current axes in the previous
  // frame, position the center's move.
  Matrix motion;
  f32_be bottom_lowering;  // How far a placed box's bottom reaches down (to the wheels).
};
GUEST_SIZE(CollisionShape, 116);
GUEST_OFFSET(CollisionShape, bounds_low, 16);
GUEST_OFFSET(CollisionShape, motion, 48);
GUEST_OFFSET(CollisionShape, bottom_lowering, 112);

// A collision object's contact for this step (from the world's pool,
// CollisionObject::AddContact).
struct Contact {
  ptr<CollisionObject> other;
  u32_be other_groups;
  uint8_t unknown_8[8];
  Vector point;
  Vector direction;  // Normal, out of the other object.
  uint8_t unknown_48[16];
  f32_be strength;  // Impulse, 0.0 if none.
  ptr<Contact> next;
  uint8_t unknown_72[8];
};
GUEST_SIZE(Contact, 80);
GUEST_OFFSET(Contact, other_groups, 4);
GUEST_OFFSET(Contact, point, 16);
GUEST_OFFSET(Contact, direction, 32);
GUEST_OFFSET(Contact, strength, 64);
GUEST_OFFSET(Contact, next, 68);

// A box-box query's contact.
struct QueryContact {
  Vector position;
  Vector normal;
  Vector push_direction;  // Pushes the first box out.
  f32_be depth;
  f32_be time;            // 0.0 to 1.0 through the tick.
  f32_be sweep_time;  // When two spheres first touch in the tick (SpheresSeparatedAfterMove).
  uint8_t unknown_60[4];
};
GUEST_SIZE(QueryContact, 64);
GUEST_OFFSET(QueryContact, push_direction, 32);
GUEST_OFFSET(QueryContact, depth, 48);
GUEST_OFFSET(QueryContact, time, 52);
GUEST_OFFSET(QueryContact, sweep_time, 56);

// Where a segment passes through a shape (slot 7, SegmentHits): the times
// along it (0 at its start, 1 at its end) it enters and leaves, and for a box
// the faces it crosses there (-1 for a sphere).
struct SegmentHit {
  guest::i32_be enter_face;
  guest::i32_be leave_face;
  f32_be enter;
  f32_be leave;
};
GUEST_SIZE(SegmentHit, 16);
GUEST_OFFSET(SegmentHit, enter, 8);

// One box as the other box's unit box sees it (its faces at -1 and 1).
struct BoxInBox {
  Vector axes[3];  // Half extents along its axes, in unit-box space.
  Vector center;
  u32_be outcode;  // Unit-box faces it's wholly beyond.
  uint8_t unknown_68[12];
  struct Corner {
    Vector point;
    u32_be outcode;
    uint8_t unknown_20[12];
  } corners[BoxShape::kCorners];
};
GUEST_SIZE(BoxInBox::Corner, 32);
GUEST_SIZE(BoxInBox, 336);
GUEST_OFFSET(BoxInBox, center, 48);
GUEST_OFFSET(BoxInBox, outcode, 64);
GUEST_OFFSET(BoxInBox, corners, 80);

// Outcode bits.
enum Outcode : uint32_t {
  kBeyondPlusX = 1,
  kBeyondMinusX = 2,
  kBeyondPlusY = 4,
  kBeyondMinusY = 8,
  kBeyondPlusZ = 16,
  kBeyondMinusZ = 32,
};

// A box-box test's working data (on the solver's stack).
struct Query {
  ptr<CollisionShape> shape_a;
  ptr<CollisionShape> shape_b;
  // Each to one of `blocks` (swapped with A and B).
  ptr<BoxInBox> b_in_a_previous;
  ptr<BoxInBox> b_in_a_current;
  ptr<BoxInBox> a_in_b_previous;
  ptr<BoxInBox> a_in_b_current;
  uint8_t unknown_24[8];
  QueryContact contact;
  Vector direction;  // Push-out direction.
  BoxInBox blocks[4];
};
GUEST_OFFSET(Query, b_in_a_previous, 8);
GUEST_OFFSET(Query, contact, 32);
GUEST_OFFSET(Query, direction, 96);
GUEST_OFFSET(Query, blocks, 112);
GUEST_SIZE(Query, 1456);

// Two collision objects the world tests against each other.
struct CollisionPair {
  uint8_t unknown_0[16];  // Its links in the two objects' pair lists.
  ptr<CollisionObject> a;
  ptr<CollisionObject> b;
  // Face that last separated the boxes: 0x3F bits A's, 0x3F00 B's (+x, -x,
  // +y, -y, +z, -z from the lowest bit), or 0.
  u32_be separating_faces;
  f32_be next_check_time;
};
GUEST_SIZE(CollisionPair, 32);
GUEST_OFFSET(CollisionPair, a, 16);
GUEST_OFFSET(CollisionPair, separating_faces, 24);
GUEST_OFFSET(CollisionPair, next_check_time, 28);

// Native shape functions for other native code; the track collision uses the
// box and shape record ones too.

void BoxSetCorners(guest::Guest& g, BoxShape* box, const Vector* low, const Vector* high);
void BoxPlace(guest::Guest& g, BoxShape* box, const Matrix* matrix, BoxShape* from);
void BoxCopy(guest::Guest& g, BoxShape* to, const BoxShape* from);
float BoxFaceDistance(guest::Guest& g, BoxShape* box, uint32_t face, const Vector* point);
Vector* BoxLowerCorner(BoxShape* box, uint32_t axis);  // sub_820BA1C8

void CollisionShapeSetUp(guest::Guest& g, CollisionShape* record, Shape* shape,
                         const Matrix* matrix, uint32_t memory);
void CollisionShapePlace(guest::Guest& g, CollisionShape* record, const Matrix* matrix);
void CollisionShapeTranslate(guest::Guest& g, CollisionShape* record, const Vector* offset);
void CollisionShapeUpdateBounds(CollisionShape* record);

// Solve returns whether the objects touched.
float CollisionPairNextCheckTime(guest::Guest& g, CollisionPair* pair);
bool CollisionPairSolve(guest::Guest& g, CollisionPair* pair);

void CollisionShapeDestruct(guest::Guest& g, CollisionShape* record);  // sub_820BA8F8
uint32_t CollisionShapePrevious(guest::Guest& g, CollisionShape* record);  // sub_820BAC48
Shape* CollisionShapeCurrent(guest::Guest& g, CollisionShape* record);    // sub_820BAC88

}  // namespace game
