// Native collision shapes and pair solver (--native_collision): shapes and
// shape records, the box-box test, and the pair response.
//
// Still recompiled: matrix math, memcpy and operator new/delete. Every float
// step keeps the original's order and fused rounding so replays match, and the
// solve and the response keep the original's frames, so the impulse's (which
// reads a fixed body's unwritten half from its frame) sits where it did.

#include "game/collision.h"
#include "base/settings.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/track_collision.h"

#include <cfloat>
#include <cmath>
#include <vector>

SBX_SETTING_BOOL(native_collision, true, "Overrides", "Cars", "Collision shapes and pair solver.");

namespace {

using game::BoxFace;
using game::BoxInBox;
using game::BoxShape;
using game::CollisionObject;
using game::CollisionPair;
using game::CollisionShape;
using game::Contact;
using game::Matrix;
using game::Query;
using game::QueryContact;
using game::RigidBody;
using game::SegmentHit;
using game::Shape;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using guest::u32_be;

constexpr uint32_t kShapeVtable = 0x82002A88;
constexpr uint32_t kBoxShapeVtable = 0x82002B10;

// Box edges as corner pairs, and per axis one of BoxShape::LowerCorner's two
// corners (the other has bit 1 flipped).
constexpr uint32_t kEdgeStarts = 0x825F0D04;
constexpr uint32_t kEdgeEnds = 0x825F0D34;
constexpr uint32_t kAxisCorners = 0x82002AEC;
// Per edge, its outward direction's +x, +y, +z face normal weights (16 bytes
// each), and the shared vector that direction is returned in.
constexpr uint32_t kEdgeFaceFactors = 0x825F0D70;
constexpr uint32_t kFaceDirectionResult = 0x826B2AC0;
// Query tests indexed by A's type x 3 + B's type.
constexpr uint32_t kPushOutTests = 0x825F0E40;
constexpr uint32_t kImpactTests = 0x825F0E64;
// Impulse to force scale.
constexpr uint32_t kImpulseScale = 0x825F0E34;
constexpr uint32_t kWorldClock = 0x826B2A60;
constexpr uint32_t kWorldStep = 0x826B2A64;

constexpr float kContactSlop = 0.01f;          // Added to push depth; squared-length floor.
constexpr float kImpactTimeLimit = 1.01f;      // Later impacts are ignored.
constexpr float kNoPush = 100000.0f;           // Edge push sentinel.
constexpr double kMinimumEdgeGap = 0.001;      // Closer edge pairs don't push.

// BoxShape::faces order.
enum BoxFaceIndex : uint32_t {
  kFacePlusX = 0,
  kFacePlusY = 1,
  kFacePlusZ = 2,
  kFaceMinusX = 3,
  kFaceMinusY = 4,
  kFaceMinusZ = 5,
};

bool On() { return SBX_GET(native_collision); }

// Flush-to-zero off for scalar float steps, as the original sets it.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c and a * b - c, rounded once from the double result.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }

float Axis(const Vector& v, uint32_t axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
void SetAxis(Vector& v, uint32_t axis, float value) {
  if (axis == 0) {
    v.x = value;
  } else if (axis == 1) {
    v.y = value;
  } else {
    v.z = value;
  }
}
Vector& Row(Matrix& m, uint32_t row) {
  return row == 0 ? m.right : row == 1 ? m.up : row == 2 ? m.forward : m.position;
}

Vector Direction(const Vector& v) { return Vector{v.x, v.y, v.z, 0.0f}; }
Vector Point(const Vector& v) { return Vector{v.x, v.y, v.z, 1.0f}; }

// --- Vector library and recompiled helpers

void VectorCopy(Guest& g, Vector* to, const Vector* from) { *to = *from; }
void VectorAddTo(Guest& g, Vector* v, const Vector* offset) {
  Scalar(g);
  game::vec::AddTo(*v, *offset);
}
void VectorScaleBy(Guest& g, Vector* v, double by) {
  Scalar(g);
  game::vec::ScaleBy(*v, by);
}
double Dot(Guest& g, const Vector* a, const Vector* b) {
  Scalar(g);
  return double(game::vec::Dot(*a, *b));
}
double LengthSquared(Guest& g, const Vector* v) {
  Scalar(g);
  return double(game::vec::Dot(*v, *v));
}
double Length(Guest& g, const Vector* v) {
  Scalar(g);
  return double(game::vec::Length(*v));
}
void Normalize(Guest& g, Vector* v) {
  Scalar(g);
  game::vec::NormalizeSelf(*v);
}
// The Point forms leave w 1.0.
void Sum(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Sum(*out, *a, *b);
}
void SumPoint(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::SumW1(*out, *a, *b);
}
void Difference(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Difference(*out, *a, *b);
}
void DifferencePoint(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::DifferenceW1(*out, *a, *b);
}
void Scaled(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::Scaled(*out, *v, by);
}
void ScaledPoint(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::ScaledW1(*out, *v, by);
}
void Cross(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Cross(*out, *a, *b);
}
// out = a - (a - b) x t.
void PointBetween(Guest& g, Vector* out, const Vector* a, const Vector* b, double t) {
  Scalar(g);
  game::vec::Lerp(*out, *a, *b, t);
}
void TransformPoint(Guest& g, Vector* out, const Matrix* matrix, const Vector* point) {
  Scalar(g);
  game::vec::TransformPoint(*out, *matrix, *point);
}
void SetIdentity(Guest& g, Matrix* matrix) { game::MatrixSetIdentity(matrix); }
void Memcpy(Guest& g, void* to, const void* from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);
}

// Rigid body accessors (vehicle_accessors.cpp).
float Mass(Guest& g, RigidBody* body) {
  g.Call(sub_825741C0, body);
  Scalar(g);
  return float(g.ctx.f1.f64);
}
bool IsFixed(Guest& g, RigidBody* body) { return (body->fixed & 0xFF) != 0; }
// 0.0 when fixed.
float MaxSpeed(Guest& g, RigidBody* body) {
  g.Call(sub_820B6740, body);
  Scalar(g);
  return float(g.ctx.f1.f64);
}
const Vector* InverseHalfExtents(Guest& g, BoxShape* box) {
  return At<Vector>(g.Call(sub_820B6720, box));
}
const Vector* HalfExtents(Guest& g, BoxShape* box) { return At<Vector>(g.Call(sub_8236FD40, box)); }

// --- Shape virtuals

uint32_t ShapeType(Guest& g, CollisionShape* record) {
  return g.CallVirtual(record->shape.get(), game::kShapeType);
}
// The original queries the type first and ignores it.
BoxShape* PreviousBox(Guest& g, CollisionShape* record) {
  ShapeType(g, record);
  return At<BoxShape>(record->previous.address);
}
BoxShape* CurrentBox(Guest& g, CollisionShape* record) {
  ShapeType(g, record);
  return At<BoxShape>(record->current.address);
}
BoxShape* AsBox(Shape* shape) { return At<BoxShape>(AddressOf(shape)); }

BoxFace* FaceOf(Guest& g, BoxShape* box, int32_t face) {
  return At<BoxFace>(g.CallVirtual(box, game::kShapeFace, face));
}
const Vector* CornerOf(Guest& g, BoxShape* box, int32_t corner) {
  return At<Vector>(g.CallVirtual(box, game::kShapeCorner, corner));
}
// slot: kShapeEdgeStart or kShapeEdgeEnd.
const Vector* EdgeCornerOf(Guest& g, BoxShape* box, uint32_t slot, uint32_t edge) {
  const uint32_t corner = g.CallVirtual(box, slot, edge);
  return At<Vector>(g.CallVirtual(box, game::kShapeCorner, corner));
}

uint32_t EdgeStart(uint32_t edge) { return *guest::Element<u32_be>(kEdgeStarts, edge); }
uint32_t EdgeEnd(uint32_t edge) { return *guest::Element<u32_be>(kEdgeEnds, edge); }

// --- Shapes

void ConstructShape(Shape* shape) {
  shape->vtable = kShapeVtable;
  shape->center = *At<Vector>(game::kZeroVector);
  shape->radius = 0.0f;
  shape->unknown_16 = 0.5f;
  shape->unknown_20 = 0.5f;
  shape->unknown_24 = 0.25f;
  shape->unknown_28 = 0.05f;
  shape->axes[0] = Vector{1.0f, 0.0f, 0.0f, 0.0f};
  shape->axes[1] = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  shape->axes[2] = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  shape->unknown_112 = 0;
}

// Shape::Shape(const&)
void CopyShape(Guest& g, Shape* to, const Shape* from) {
  to->vtable = kShapeVtable;
  to->unknown_16 = from->unknown_16;
  to->unknown_20 = from->unknown_20;
  to->unknown_24 = from->unknown_24;
  to->unknown_28 = from->unknown_28;
  to->radius = from->radius;
  to->center = from->center;
  Memcpy(g, to->axes, from->axes, sizeof(to->axes));
  to->unknown_112 = from->unknown_112;
}

void ConstructBox(Guest& g, BoxShape* box, const Vector* low, const Vector* high) {
  ConstructShape(&box->shape);
  box->shape.vtable = kBoxShapeVtable;
  box->half_extents.w = 0.0f;
  box->inverse_half_extents.w = 0.0f;
  for (Vector& corner : box->corners) {
    corner.w = 0.0f;
  }
  for (BoxFace& face : box->faces) {
    face.direction.w = 0.0f;
  }
  game::BoxSetCorners(g, box, low, high);
}

// Shape::DeletingDestructor
void DeleteShape(Guest& g, Shape* shape, uint32_t flags) {
  shape->vtable = kShapeVtable;
  if (flags & 1) {
    g.Call(sub_8258C868, shape);  // operator delete
  }
}

// BoxShape::Clone: memory 0 allocates.
uint32_t CloneBox(Guest& g, BoxShape* box, uint32_t memory) {
  if (memory == 0) {
    memory = g.Call(sub_8258C000, uint32_t(sizeof(BoxShape)), memory);  // operator new
    if (memory == 0) {
      return 0;
    }
  }
  ConstructBox(g, At<BoxShape>(memory), &box->corners[7], &box->corners[0]);
  return memory;
}

// BoxShape::FaceDirection: returned in one shared vector.
Vector* BoxFaceDirection(Guest& g, BoxShape* box, uint32_t edge) {
  struct Temporaries {
    Vector along_z, along_y, along_x, along_xy, sum;
  };
  GuestFrame<Temporaries> t(g);
  const Vector* factors = guest::Element<Vector>(kEdgeFaceFactors, edge);
  Scaled(g, &t->along_z, &box->faces[kFacePlusZ].direction, factors->z);
  Scaled(g, &t->along_y, &box->faces[kFacePlusY].direction, factors->y);
  Scaled(g, &t->along_x, &box->faces[kFacePlusX].direction, factors->x);
  Sum(g, &t->along_xy, &t->along_x, &t->along_y);
  Sum(g, &t->sum, &t->along_xy, &t->along_z);
  Vector* result = At<Vector>(kFaceDirectionResult);
  VectorCopy(g, result, &t->sum);
  return result;
}

// --- Shape record

void UpdateMotionTurn(Guest& g, CollisionShape* record) {
  const Shape* previous = record->previous;
  const Shape* current = record->current;
  for (uint32_t row = 0; row < 3; row++) {
    for (uint32_t column = 0; column < 3; column++) {
      const float along = float(Dot(g, &current->axes[row], &previous->axes[column]));
      SetAxis(Row(record->motion, row), column, along);
    }
  }
}

// The center's move, then turned about the current center.
void UpdateMotionPosition(Guest& g, CollisionShape* record) {
  struct Temporaries {
    Vector move, row, negated, turned;
  };
  GuestFrame<Temporaries> t(g);
  const Shape* previous = record->previous;
  const Shape* current = record->current;
  Difference(g, &t->move, &current->center, &previous->center);
  t->row = Point(t->move);
  VectorCopy(g, &record->motion.position, &t->row);
  Scalar(g);
  t->negated = Vector{-float(current->center.x), -float(current->center.y),
                      -float(current->center.z), 0.0f};
  TransformPoint(g, &t->turned, &record->motion, &t->negated);
  Sum(g, &t->move, &t->turned, &current->center);
  t->row = Point(t->move);
  VectorCopy(g, &record->motion.position, &t->row);
}

// CollisionShape::UpdateMotion
void UpdateMotion(Guest& g, CollisionShape* record) {
  UpdateMotionTurn(g, record);
  UpdateMotionPosition(g, record);
}

// --- Box-box test

uint32_t PointOutcode(const Vector& point) {
  uint32_t code = 0;
  if (point.x > 1.0f) {
    code = game::kBeyondPlusX;
  } else if (point.x < -1.0f) {
    code = game::kBeyondMinusX;
  }
  if (point.y > 1.0f) {
    code |= game::kBeyondPlusY;
  } else if (point.y < -1.0f) {
    code |= game::kBeyondMinusY;
  }
  if (point.z > 1.0f) {
    code |= game::kBeyondPlusZ;
  } else if (point.z < -1.0f) {
    code |= game::kBeyondMinusZ;
  }
  return code;
}

// BoxShape::RelativeCenter: B's center in A's unit box.
void RelativeCenter(Guest& g, BoxShape* a, BoxInBox* block, BoxShape* b) {
  for (uint32_t axis = 0; axis < 3; axis++) {
    const BoxFace& face = a->faces[axis];
    const float along = float(Dot(g, &b->shape.center, &face.direction));
    const float offset = along - face.distance;
    SetAxis(block->center, axis, MulAdd(offset, Axis(a->inverse_half_extents, axis), 1.0f));
  }
}

// BoxShape::RelativePlacement: B in A's unit box.
void RelativePlacement(Guest& g, BoxShape* a, BoxInBox* block, BoxShape* b) {
  RelativeCenter(g, a, block, b);
  // The game's multiply order per entry; it matters for rounding.
  enum Order { kInverseHalf, kHalfDot, kInverseDot };
  static constexpr Order kOrder[3][3] = {{kInverseHalf, kHalfDot, kInverseHalf},
                                         {kInverseDot, kHalfDot, kInverseDot},
                                         {kInverseDot, kHalfDot, kInverseDot}};
  for (uint32_t j = 0; j < 3; j++) {
    for (uint32_t i = 0; i < 3; i++) {
      const float dot = float(Dot(g, &b->faces[j].direction, &a->faces[i].direction));
      const float inverse = Axis(a->inverse_half_extents, i);
      const float half = Axis(b->half_extents, j);
      float entry;
      if (kOrder[j][i] == kInverseHalf) {
        const float scale = inverse * half;
        entry = scale * dot;
      } else if (kOrder[j][i] == kHalfDot) {
        const float scaled = half * dot;
        entry = scaled * inverse;
      } else {
        const float scaled = inverse * dot;
        entry = scaled * half;
      }
      SetAxis(block->axes[j], i, entry);
    }
  }
}

// BoxBox::Outcode
uint32_t BlockOutcode(Guest& g, const BoxInBox* block) {
  Scalar(g);
  static constexpr uint32_t kPlus[3] = {game::kBeyondPlusX, game::kBeyondPlusY,
                                        game::kBeyondPlusZ};
  static constexpr uint32_t kMinus[3] = {game::kBeyondMinusX, game::kBeyondMinusY,
                                         game::kBeyondMinusZ};
  uint32_t code = 0;
  for (uint32_t axis = 0; axis < 3; axis++) {
    float reach = std::fabs(float(Axis(block->axes[2], axis))) +
                  std::fabs(float(Axis(block->axes[1], axis)));
    reach = reach + std::fabs(float(Axis(block->axes[0], axis)));
    reach = reach + 1.0f;
    const float center = Axis(block->center, axis);
    const float beyond_plus = center - reach;
    if (beyond_plus > 0.0f) {
      code |= kPlus[axis];
    } else {
      const float beyond_minus = center + reach;
      if (beyond_minus < 0.0f) {
        code |= kMinus[axis];
      }
    }
  }
  return code;
}

// BoxBox::BlockCorners
void BlockCorners(Guest& g, BoxInBox* block) {
  struct Temporaries {
    Vector step, result, sum_1, sum_2, sum_3, offset;
  };
  GuestFrame<Temporaries> t(g);
  SumPoint(g, &t->sum_1, &block->center, &block->axes[0]);
  SumPoint(g, &t->sum_2, &t->sum_1, &block->axes[1]);
  SumPoint(g, &t->sum_3, &t->sum_2, &block->axes[2]);
  t->offset = Direction(t->sum_3);
  VectorCopy(g, &block->corners[0].point, &t->offset);
  struct Step {
    uint32_t to, from, axis;
    bool add;
  };
  static constexpr Step kSteps[] = {{1, 0, 0, false}, {3, 1, 1, false}, {2, 3, 0, true},
                                    {6, 2, 2, false}, {4, 6, 1, true},  {5, 4, 0, false},
                                    {7, 5, 1, false}};
  for (const Step& step : kSteps) {
    ScaledPoint(g, &t->step, &block->axes[step.axis], 2.0);
    t->offset = Direction(t->step);
    if (step.add) {
      Sum(g, &t->result, &block->corners[step.from].point, &t->offset);
    } else {
      Difference(g, &t->result, &block->corners[step.from].point, &t->offset);
    }
    VectorCopy(g, &block->corners[step.to].point, &t->result);
  }
  Scalar(g);
  for (BoxInBox::Corner& corner : block->corners) {
    corner.outcode = PointOutcode(corner.point);
  }
}

// BoxBox::MoveCorners
void MoveCorners(Guest& g, BoxInBox* block, const Vector* offset) {
  for (BoxInBox::Corner& corner : block->corners) {
    VectorAddTo(g, &corner.point, offset);
    corner.outcode = PointOutcode(corner.point);
  }
}

// BoxBox::FaceSeparates: at both placements.
bool FaceSeparates(Guest& g, const BoxFace* previous_face, const BoxFace* current_face,
                   BoxShape* previous, BoxShape* current) {
  auto beyond = [&g](const BoxFace* face, BoxShape* box, float& reach) {
    const float x = std::fabs(float(Dot(g, &box->faces[kFacePlusX].direction, &face->direction)));
    const float y = std::fabs(float(Dot(g, &box->faces[kFacePlusY].direction, &face->direction)));
    const float z = std::fabs(float(Dot(g, &box->faces[kFacePlusZ].direction, &face->direction)));
    const float reach_y = box->half_extents.y * y;
    const float reach_yz = MulAdd(box->half_extents.z, z, reach_y);
    reach = MulAdd(box->half_extents.x, x, reach_yz);
    const float along = float(Dot(g, &box->shape.center, &face->direction));
    return along - face->distance;
  };
  float reach;
  const float before = beyond(previous_face, previous, reach);
  if (before < reach) {
    return false;
  }
  const float now = beyond(current_face, current, reach);
  return now > reach;
}

// Lowest set bit of +x, -x, +y, -y, +z, else -z.
int32_t SeparatingFace(uint32_t bits) {
  if (bits & 1) return kFacePlusX;
  if (bits & 2) return kFaceMinusX;
  if (bits & 4) return kFacePlusY;
  if (bits & 8) return kFaceMinusY;
  if (bits & 16) return kFacePlusZ;
  return kFaceMinusZ;
}

// BoxBox::Separated: tries the cached face first. If not separated, clears
// the cache and builds the blocks' corners for the impacts.
bool BoxBoxSeparated(Guest& g, Query* query, u32_be* cache) {
  BoxShape* previous_a = PreviousBox(g, query->shape_a);
  BoxShape* current_a = CurrentBox(g, query->shape_a);
  BoxShape* previous_b = PreviousBox(g, query->shape_b);
  BoxShape* current_b = CurrentBox(g, query->shape_b);
  const uint32_t bits = *cache;
  if (bits & 0x3F) {
    const int32_t face = SeparatingFace(bits);
    const BoxFace* now = FaceOf(g, current_a, face);
    const BoxFace* before = FaceOf(g, previous_a, face);
    if (FaceSeparates(g, before, now, previous_b, current_b)) {
      return true;
    }
  } else if (bits & 0x3F00) {
    const int32_t face = SeparatingFace(bits >> 8);
    const BoxFace* now = FaceOf(g, current_b, face);
    const BoxFace* before = FaceOf(g, previous_b, face);
    if (FaceSeparates(g, before, now, previous_a, current_a)) {
      return true;
    }
  }
  BoxInBox* b_in_a_previous = query->b_in_a_previous;
  BoxInBox* b_in_a_current = query->b_in_a_current;
  BoxInBox* a_in_b_previous = query->a_in_b_previous;
  BoxInBox* a_in_b_current = query->a_in_b_current;
  RelativePlacement(g, previous_a, b_in_a_previous, previous_b);
  b_in_a_previous->outcode = BlockOutcode(g, b_in_a_previous);
  RelativePlacement(g, current_a, b_in_a_current, current_b);
  b_in_a_current->outcode = BlockOutcode(g, b_in_a_current);
  if (const uint32_t both = b_in_a_previous->outcode & b_in_a_current->outcode) {
    *cache = both;
    return true;
  }
  RelativePlacement(g, previous_b, a_in_b_previous, previous_a);
  a_in_b_previous->outcode = BlockOutcode(g, a_in_b_previous);
  RelativePlacement(g, current_b, a_in_b_current, current_a);
  a_in_b_current->outcode = BlockOutcode(g, a_in_b_current);
  if (const uint32_t both = a_in_b_previous->outcode & a_in_b_current->outcode) {
    *cache = both << 8;
    return true;
  }
  *cache = 0;
  BlockCorners(g, b_in_a_previous);
  BlockCorners(g, b_in_a_current);
  BlockCorners(g, a_in_b_previous);
  BlockCorners(g, a_in_b_current);
  return false;
}

// BoxBox::SeparatedAfterMove: after a response moved the boxes.
bool BoxBoxSeparatedAfterMove(Guest& g, Query* query) {
  BoxShape* a = CurrentBox(g, query->shape_a);
  BoxShape* b = CurrentBox(g, query->shape_b);
  BoxInBox* b_in_a = query->b_in_a_current;
  BoxInBox* b_in_a_before = query->b_in_a_previous;
  BoxInBox* a_in_b_before = query->a_in_b_previous;
  BoxInBox* a_in_b = query->a_in_b_current;
  struct Temporaries {
    Vector b_in_a_was, offset, a_in_b_was, change;
  };
  GuestFrame<Temporaries> t(g);
  t->b_in_a_was = Direction(b_in_a->center);
  RelativeCenter(g, a, b_in_a, b);
  b_in_a->outcode = BlockOutcode(g, b_in_a);
  if (b_in_a_before->outcode & b_in_a->outcode) {
    return true;
  }
  t->a_in_b_was = Direction(a_in_b->center);
  RelativeCenter(g, b, a_in_b, a);
  a_in_b->outcode = BlockOutcode(g, a_in_b);
  if (a_in_b_before->outcode & a_in_b->outcode) {
    return true;
  }
  DifferencePoint(g, &t->change, &b_in_a->center, &t->b_in_a_was);
  t->offset = Direction(t->change);
  MoveCorners(g, b_in_a, &t->offset);
  DifferencePoint(g, &t->change, &a_in_b->center, &t->a_in_b_was);
  t->offset = Direction(t->change);
  MoveCorners(g, a_in_b, &t->offset);
  return false;
}

bool SpheresSeparatedAfterMove(Guest& g, Query* query);

// Query::Separated, Query::SeparatedAfterMove: non-box shapes (none in the
// game) take the spheres' sweep.
uint32_t QuerySeparated(Guest& g, Query* query, u32_be* cache) {
  if (ShapeType(g, query->shape_a) == game::kBoxType &&
      ShapeType(g, query->shape_b) == game::kBoxType) {
    return BoxBoxSeparated(g, query, cache);
  }
  return SpheresSeparatedAfterMove(g, query) ? 1 : 0;
}

uint32_t QuerySeparatedAfterMove(Guest& g, Query* query) {
  if (ShapeType(g, query->shape_a) == game::kBoxType &&
      ShapeType(g, query->shape_b) == game::kBoxType) {
    return BoxBoxSeparatedAfterMove(g, query);
  }
  return SpheresSeparatedAfterMove(g, query) ? 1 : 0;
}

// Contact::Set, Contact::Flip
void SetContact(Guest& g, QueryContact* contact, const Vector* position, const Vector* normal,
                double depth, double time) {
  VectorCopy(g, &contact->position, position);
  VectorCopy(g, &contact->normal, normal);
  VectorCopy(g, &contact->push_direction, normal);
  contact->depth = float(depth);
  contact->time = float(time);
}

void FlipContact(Guest& g, QueryContact* contact) {
  VectorScaleBy(g, &contact->normal, -1.0);
  VectorScaleBy(g, &contact->push_direction, -1.0);
}

template <typename T>
void Swap(guest::ptr<T>& a, guest::ptr<T>& b) {
  const uint32_t was_a = a.address;
  a.address = b.address;
  b.address = was_a;
}

// BoxBox::SwapForImpact, SwapForPushOut: B against A for the second half.
void SwapForImpact(Guest& g, Query* query) {
  FlipContact(g, &query->contact);
  Swap(query->shape_a, query->shape_b);
  Swap(query->b_in_a_current, query->a_in_b_current);
  Swap(query->b_in_a_previous, query->a_in_b_previous);
}

void SwapForPushOut(Guest& g, Query* query) {
  VectorScaleBy(g, &query->direction, -1.0);
  FlipContact(g, &query->contact);
  Swap(query->shape_a, query->shape_b);
  Swap(query->b_in_a_current, query->a_in_b_current);
}

// Whether a corner moving was -> now (in B's unit box) crosses the face on
// `axis` within the face and before `earliest`; updates `earliest`.
bool CornerCrossesFace(const Vector& was, const Vector& now, uint32_t axis, bool plus,
                       float& earliest) {
  const uint32_t u = axis == 0 ? 1 : 0;  // The other two axes, as the game takes them.
  const uint32_t v = axis == 2 ? 1 : 2;
  const float start = Axis(was, axis);
  float move, to_face;
  if (plus) {
    move = start - Axis(now, axis);
    to_face = start - 1.0f;
  } else {
    move = Axis(now, axis) - start;
    to_face = -(start + 1.0f);
  }
  const float limit = move * earliest;
  if (!(to_face < limit)) {
    return false;
  }
  const float t = to_face / move;
  const float u_move = Axis(now, u) - Axis(was, u);
  if (!(std::fabs(MulAdd(u_move, t, Axis(was, u))) < 1.0f)) {
    return false;
  }
  const float v_move = Axis(now, v) - Axis(was, v);
  if (!(std::fabs(MulAdd(v_move, t, Axis(was, v))) < 1.0f)) {
    return false;
  }
  earliest = t;
  return true;
}

// BoxBox::CornerImpacts: the earliest corner of A crossing into B sets the
// contact.
void CornerImpacts(Guest& g, Query* query) {
  Scalar(g);
  float earliest = query->contact.time;
  for (uint32_t k = 0; k < BoxShape::kCorners; k++) {
    const BoxInBox::Corner& was = query->a_in_b_previous->corners[k];
    const BoxInBox::Corner& now = query->a_in_b_current->corners[k];
    if (was.outcode & now.outcode) {
      continue;
    }
    const uint32_t left = was.outcode & ~uint32_t(now.outcode);
    if (left == 0) {
      continue;
    }
    uint32_t face = kFacePlusX;
    for (uint32_t axis = 0; axis < 3; axis++) {
      if (left & (game::kBeyondPlusX << (2 * axis))) {
        if (CornerCrossesFace(was.point, now.point, axis, true, earliest)) {
          face = axis;
        }
      } else if (left & (game::kBeyondMinusX << (2 * axis))) {
        if (CornerCrossesFace(was.point, now.point, axis, false, earliest)) {
          face = axis + 3;
        }
      }
    }
    if (earliest < query->contact.time) {
      BoxShape* a = CurrentBox(g, query->shape_a);
      BoxShape* b = CurrentBox(g, query->shape_b);
      const float outside = game::BoxFaceDistance(g, b, face, CornerOf(g, a, k));
      const BoxFace* hit = FaceOf(g, b, face);
      const Vector* corner = CornerOf(g, a, k);
      SetContact(g, &query->contact, corner, &hit->direction, -double(outside), earliest);
      Scalar(g);
    }
  }
}

// BoxBox::FindImpact
void BoxBoxFindImpact(Guest& g, Query* query) {
  for (int pass = 0; pass < 2; pass++) {
    CornerImpacts(g, query);
    SwapForImpact(g, query);
  }
}

// Contact::SetWithPush: a separate push-out direction.
void SetContactWithPush(QueryContact* contact, const Vector* position, const Vector* normal,
                        const Vector* push, float depth, float time) {
  contact->position = *position;
  contact->normal = *normal;
  contact->push_direction = *push;
  contact->depth = depth;
  contact->time = time;
}

// BoxBox::PushOutAlong: a unit-box push along one axis; keeps the smallest
// that clears the faces at -1 and 1, and the face it leaves by.
void PushOutAlong(f32_be* smallest, guest::i32_be* face, float along, float position,
                  int32_t plus_face, int32_t minus_face) {
  if (along > 0.0f) {
    const float room = 1.0f - position;
    if (!(*smallest * along > room)) {
      return;
    }
    *smallest = room / along;
    *face = plus_face;
  } else if (along < 0.0f) {
    const float room = position + 1.0f;
    if (!(-(*smallest * along) > room)) {
      return;
    }
    *smallest = -(room / along);
    *face = minus_face;
  }
}

// BoxBox::PushOutCorners: the corner of A needing the longest push out of B
// along the query's direction sets the contact.
void PushOutCorners(Guest& g, Query* query) {
  BoxShape* a = CurrentBox(g, query->shape_a);
  BoxShape* b = CurrentBox(g, query->shape_b);
  struct Temporaries {
    f32_be way_out;       // Unit-box push so far.
    guest::i32_be face;   // Face it leaves by.
    uint8_t unknown_8[8];
    Vector along;         // Direction in B's unit box.
    Vector push;          // Longest push, unit box.
    Vector total, along_z, along_y, along_x, along_xy;
  };
  GuestFrame<Temporaries> t(g);
  Scalar(g);
  t->along.w = 0.0f;
  for (uint32_t axis = 0; axis < 3; axis++) {
    const BoxFace* face = FaceOf(g, b, axis);
    const float along = float(Dot(g, &face->direction, &query->direction));
    const Vector* inverse = InverseHalfExtents(g, b);
    Scalar(g);
    SetAxis(t->along, axis, Axis(*inverse, axis) * along);
  }
  if (LengthSquared(g, &t->along) == 0.0) {
    return;
  }
  const BoxInBox* block = query->a_in_b_current;
  float longest = 0.0f;
  int32_t longest_face = -1;
  int32_t longest_corner = -1;
  for (int32_t k = 0; k < int32_t(BoxShape::kCorners); k++) {
    const BoxInBox::Corner& corner = block->corners[k];
    if (corner.outcode != 0) {
      continue;
    }
    t->way_out = FLT_MAX;
    t->face = -1;
    for (uint32_t axis = 0; axis < 3; axis++) {
      PushOutAlong(&t->way_out, &t->face, Axis(t->along, axis), Axis(corner.point, axis),
                   int32_t(axis), int32_t(axis + 3));
    }
    if (longest < t->way_out) {
      longest_face = t->face;
      longest = t->way_out;
      longest_corner = k;
    }
  }
  if (!(longest > 0.0f)) {
    return;
  }
  // Back to world units.
  Scaled(g, &t->push, &t->along, longest);
  Vector* parts[3] = {&t->along_x, &t->along_y, &t->along_z};
  for (int32_t axis = 2; axis >= 0; axis--) {
    const Vector* half = HalfExtents(g, b);
    const BoxFace* face = FaceOf(g, b, axis);
    Scalar(g);
    const float length = Axis(*half, axis) * Axis(t->push, axis);
    Scaled(g, parts[axis], &face->direction, length);
  }
  Sum(g, &t->along_xy, &t->along_x, &t->along_y);
  Sum(g, &t->total, &t->along_xy, &t->along_z);
  const float depth = float(Length(g, &t->total));
  if (!(depth > query->contact.depth)) {
    return;
  }
  const BoxFace* face = FaceOf(g, b, longest_face);
  const Vector* point = CornerOf(g, a, longest_corner);
  SetContactWithPush(&query->contact, point, &face->direction, &query->direction, depth, 0.0f);
}

// `faces`: the outcode bits the edge's ends differ in.
bool EdgeCrossesFace(const Vector& start, const Vector& end, uint32_t faces) {
  for (uint32_t axis = 0; axis < 3; axis++) {
    // The other two axes, as the game takes them.
    static constexpr uint32_t kFirst[3] = {1, 0, 1};
    static constexpr uint32_t kSecond[3] = {2, 2, 0};
    const uint32_t u = kFirst[axis];
    const uint32_t v = kSecond[axis];
    for (int side = 0; side < 2; side++) {
      if (!(faces & (game::kBeyondPlusX << (2 * axis + side)))) {
        continue;
      }
      const float from = Axis(start, axis);
      const float to_face = side == 0 ? from - 1.0f : from + 1.0f;
      const float span = from - Axis(end, axis);
      const float t = to_face / span;
      const float u_span = Axis(end, u) - Axis(start, u);
      if (std::fabs(MulAdd(u_span, t, Axis(start, u))) > 1.0f) {
        continue;
      }
      const float v_span = Axis(end, v) - Axis(start, v);
      if (std::fabs(MulAdd(v_span, t, Axis(start, v))) > 1.0f) {
        continue;
      }
      return true;
    }
  }
  return false;
}

// BoxBox::EdgesCrossing: per edge, whether it passes through a unit-box face.
bool EdgesCrossing(Guest& g, uint32_t crossing[BoxShape::kEdges], const BoxInBox* block) {
  Scalar(g);
  bool any = false;
  for (uint32_t edge = 0; edge < BoxShape::kEdges; edge++) {
    const BoxInBox::Corner& start = block->corners[EdgeStart(edge)];
    const BoxInBox::Corner& end = block->corners[EdgeEnd(edge)];
    crossing[edge] = 0;
    const uint32_t start_code = start.outcode, end_code = end.outcode;
    if ((start_code & end_code) || !(start_code | end_code) || !(start_code ^ end_code)) {
      continue;
    }
    if (EdgeCrossesFace(start.point, end.point, start_code ^ end_code)) {
      crossing[edge] = 1;
      any = true;
    }
  }
  return any;
}

// BoxBox::PushOutEdges: the smallest gap over crossing edge pairs, pushing
// along the query's direction, sets the contact.
void PushOutEdges(Guest& g, Query* query) {
  BoxShape* a = CurrentBox(g, query->shape_a);
  BoxShape* b = CurrentBox(g, query->shape_b);
  uint32_t a_crossing[BoxShape::kEdges];
  uint32_t b_crossing[BoxShape::kEdges];
  if (!EdgesCrossing(g, a_crossing, query->a_in_b_current) ||
      !EdgesCrossing(g, b_crossing, query->b_in_a_current)) {
    return;
  }
  struct Temporaries {
    Vector normal, middles_half, edge_a, edge_b, best_normal, best_point, flipped, middles,
        between, midpoint, sum_a, sum_b;
  };
  GuestFrame<Temporaries> t(g);
  float best = kNoPush;
  for (uint32_t i = 0; i < BoxShape::kEdges; i++) {
    if (!a_crossing[i]) {
      continue;
    }
    for (uint32_t j = 0; j < BoxShape::kEdges; j++) {
      if (!b_crossing[j]) {
        continue;
      }
      const Vector* a_start = EdgeCornerOf(g, a, game::kShapeEdgeStart, i);
      const Vector* a_end = EdgeCornerOf(g, a, game::kShapeEdgeEnd, i);
      const Vector* b_start = EdgeCornerOf(g, b, game::kShapeEdgeStart, j);
      const Vector* b_end = EdgeCornerOf(g, b, game::kShapeEdgeEnd, j);
      Difference(g, &t->edge_a, a_end, a_start);
      Difference(g, &t->edge_b, b_end, b_start);
      Cross(g, &t->normal, &t->edge_a, &t->edge_b);
      if (LengthSquared(g, &t->normal) == 0.0) {
        continue;  // Parallel edges.
      }
      Normalize(g, &t->normal);
      const Vector* away = At<Vector>(g.CallVirtual(b, game::kShapeFaceDirection, j));
      if (Dot(g, &t->normal, away) > 0.0) {
        Scaled(g, &t->flipped, &t->normal, -1.0);
        VectorCopy(g, &t->normal, &t->flipped);
      }
      Difference(g, &t->between, b_start, a_start);
      const float gap = float(Dot(g, &t->between, &t->normal));
      if (double(gap) < kMinimumEdgeGap) {
        continue;
      }
      // The midpoints no farther apart than one of the edges is long.
      Sum(g, &t->sum_b, b_start, b_end);
      Sum(g, &t->sum_a, a_start, a_end);
      Difference(g, &t->middles, &t->sum_a, &t->sum_b);
      Scaled(g, &t->middles_half, &t->middles, 0.5);
      const double apart = LengthSquared(g, &t->middles_half);
      const double length_a = LengthSquared(g, &t->edge_a);
      if (apart > length_a) {
        const double apart_again = LengthSquared(g, &t->middles_half);
        const double length_b = LengthSquared(g, &t->edge_b);
        if (apart_again > length_b) {
          continue;
        }
      }
      if (!(Dot(g, &query->direction, &t->normal) > 0.0)) {
        continue;
      }
      if (!(gap < best)) {
        continue;
      }
      best = gap;
      VectorCopy(g, &t->best_normal, &t->normal);
      PointBetween(g, &t->midpoint, b_start, b_end, 0.5);
      VectorCopy(g, &t->best_point, &t->midpoint);
    }
  }
  Scalar(g);
  if (best < kNoPush && best > query->contact.depth) {
    SetContact(g, &query->contact, &t->best_point, &t->best_normal, best, 0.0);
  }
}

// BoxBox::FindPushOut: edges only when no corner pushed.
void BoxBoxFindPushOut(Guest& g, Query* query) {
  if (query->b_in_a_current->outcode != 0 || query->a_in_b_current->outcode != 0) {
    return;
  }
  PushOutCorners(g, query);
  SwapForPushOut(g, query);
  PushOutCorners(g, query);
  SwapForPushOut(g, query);
  Scalar(g);
  if (!(query->contact.depth > 0.0f)) {
    PushOutEdges(g, query);
  }
}

// Query::FindImpact, Query::FindPushOut: dispatched through the guest tables
// so recompiled callers reach the box-box tests too.
void ResetContact(Guest& g, Query* query) {
  Scalar(g);
  query->contact.depth = 0.0f;
  query->contact.time = 2.0f;
  query->contact.sweep_time = 2.0f;
}

void RunTest(Guest& g, Query* query, uint32_t table) {
  const uint32_t type_a = ShapeType(g, query->shape_a);
  const uint32_t type_b = ShapeType(g, query->shape_b);
  g.CallAddress(*guest::Element<u32_be>(table, type_a * 3 + type_b), query);
  Scalar(g);
}

bool QueryFindImpact(Guest& g, Query* query) {
  ResetContact(g, query);
  RunTest(g, query, kImpactTests);
  return query->contact.time < kImpactTimeLimit;
}

bool QueryFindPushOut(Guest& g, Query* query, const Vector* direction) {
  VectorCopy(g, &query->direction, direction);
  ResetContact(g, query);
  RunTest(g, query, kPushOutTests);
  return query->contact.depth > 0.0f;
}

void ConstructQuery(Query* query) {
  query->contact.position.w = 0.0f;
  query->contact.normal.w = 0.0f;
  query->contact.push_direction.w = 0.0f;
  query->direction.w = 0.0f;
  guest::ptr<BoxInBox>* blocks[4] = {&query->b_in_a_previous, &query->b_in_a_current,
                                     &query->a_in_b_previous, &query->a_in_b_current};
  for (int i = 0; i < 4; i++) {
    for (BoxInBox::Corner& corner : query->blocks[i].corners) {
      corner.point.w = 0.0f;
    }
    *blocks[i] = &query->blocks[i];
  }
  query->shape_a = nullptr;
  query->shape_b = nullptr;
}

// --- Pair

// The push is depth along the contact's push direction, into `push`; the
// object moves by its share of it (`offset`).
void PushOut(Guest& g, CollisionObject* object, const QueryContact* contact, float depth,
             float share, Vector* push, Vector* offset) {
  Scaled(g, push, &contact->push_direction, depth);
  Scaled(g, offset, push, share);
  game::CollisionObjectTranslate(g, object, offset);
  Scalar(g);
}

// CollisionPair::Respond: push-out shares are the other's mass over both; a
// fixed body isn't moved and the other takes it all. Its frame is the
// original's (the force at +80, the scaled vectors at +96 and +112), so
// RigidBody::ContactImpulseWith's sits where it did.
void Respond(Guest& g, CollisionObject* a, CollisionObject* b, const QueryContact* contact) {
  guest::StackFrame frame(g.ctx, 240);
  Vector* force = At<Vector>(frame.Local(80));
  Vector* scaled_96 = At<Vector>(frame.Local(96));
  Vector* scaled_112 = At<Vector>(frame.Local(112));
  Scalar(g);
  const float depth = contact->depth + kContactSlop;
  const bool push_a = (a->push_out_groups & b->groups) != 0;
  bool push_b = (b->push_out_groups & a->groups) != 0;
  if ((push_a || push_b) && depth > 0.0f) {
    const float mass_a = Mass(g, a->body);
    const float masses = Mass(g, b->body) + mass_a;
    const float inverse_masses = 1.0f / masses;
    float share_a = 1.0f;
    if (IsFixed(g, b->body)) {
      push_b = false;
    } else {
      share_a = Mass(g, b->body) * inverse_masses;
    }
    float share_b = -1.0f;
    if (!IsFixed(g, a->body)) {
      share_b = -(Mass(g, a->body) * inverse_masses);
      if (push_a) {
        PushOut(g, a, contact, depth, share_a, scaled_96, scaled_112);
      }
    }
    if (push_b) {
      PushOut(g, b, contact, depth, share_b, scaled_112, scaled_96);
    }
  }

  const bool impulse_a = (a->response_groups & b->groups) != 0;
  const bool impulse_b = (b->response_groups & a->groups) != 0;
  float impulse = 0.0f;
  if (impulse_a || impulse_b) {
    force->w = 0.0f;
    impulse = game::RigidBodyContactImpulseWith(g, a->body, &contact->position, &contact->normal,
                                                b->body);
    Scalar(g);
    const float scale = *At<f32_be>(kImpulseScale);
    Scaled(g, scaled_112, &contact->normal, scale * impulse);
    VectorCopy(g, force, scaled_112);
    if (impulse_a) {
      game::CollisionObjectAccumulateForce(g, a, &contact->position, force);
    }
    if (impulse_b) {
      Scaled(g, scaled_112, force, -1.0);
      game::CollisionObjectAccumulateForce(g, b, &contact->position, scaled_112);
    }
  }

  // CollisionObject::AddContact: null when the pool is used up.
  if (Contact* added = game::CollisionObjectAddContact(g, a)) {
    VectorCopy(g, &added->direction, &contact->normal);
    VectorCopy(g, &added->point, &contact->position);
    added->strength = impulse;
    added->other = b;
    added->other_groups = b->groups;
  }
  if (Contact* added = game::CollisionObjectAddContact(g, b)) {
    Scaled(g, scaled_112, &contact->normal, -1.0);
    VectorCopy(g, &added->direction, scaled_112);
    VectorCopy(g, &added->point, &contact->position);
    added->strength = impulse;
    added->other = a;
    added->other_groups = a->groups;
  }
}

bool PushesBothWays(const CollisionObject* a, const CollisionObject* b) {
  return (a->push_out_groups & b->groups) != 0 && (a->groups & b->push_out_groups) != 0;
}

// B's previous center to A's, scaled per axis by both objects' sizes;
// (1, 0, 0) when too short. `between` and `unit_x` are the original's frame
// slots.
void PushOutDirection(Guest& g, CollisionObject* a, CollisionObject* b, Vector* direction,
                      Vector* between, Vector* unit_x) {
  direction->w = 0.0f;
  const Vector* previous_b = &b->shape.previous->center;
  const Vector* previous_a = &a->shape.previous->center;
  Difference(g, between, previous_a, previous_b);
  VectorCopy(g, direction, between);
  Scalar(g);
  for (uint32_t axis = 0; axis < 3; axis++) {
    const float sizes = Axis(a->size, axis) * Axis(b->size, axis);
    SetAxis(*direction, axis, sizes * Axis(*direction, axis));
  }
  if (LengthSquared(g, direction) < kContactSlop) {
    *unit_x = Vector{1.0f, 0.0f, 0.0f, 0.0f};
    VectorCopy(g, direction, unit_x);
  }
  Normalize(g, direction);
}

}  // namespace

// --- Exported to other native code (game/collision.h)

// BoxShape::SetCorners: from its low and high corners, in its own space.
void game::BoxSetCorners(Guest& g, BoxShape* box, const Vector* low, const Vector* high) {
  struct Temporaries {
    Vector sum, half, axis;
  };
  GuestFrame<Temporaries> t(g);
  Sum(g, &t->sum, low, high);
  Scaled(g, &t->half, &t->sum, 0.5);
  VectorCopy(g, &box->shape.center, &t->half);
  Difference(g, &t->half, high, low);
  const double diagonal = Length(g, &t->half);
  box->shape.radius = float(diagonal) * 0.5f;
  Difference(g, &t->half, high, low);
  Scaled(g, &t->sum, &t->half, 0.5);
  VectorCopy(g, &box->half_extents, &t->sum);
  Scalar(g);
  box->inverse_half_extents.x = 1.0f / box->half_extents.x;
  box->inverse_half_extents.y = 1.0f / box->half_extents.y;
  box->inverse_half_extents.z = 1.0f / box->half_extents.z;
  for (uint32_t i = 0; i < BoxShape::kCorners; i++) {
    Vector& corner = box->corners[i];
    corner.x = (i & 1) ? low->x : high->x;
    corner.y = (i & 2) ? low->y : high->y;
    corner.z = (i & 4) ? low->z : high->z;
  }
  // Plus faces through the high corner, minus faces through the low one.
  static constexpr float kNormals[BoxShape::kFaces][3] = {{1.0f, 0.0f, 0.0f},  {0.0f, 1.0f, 0.0f},
                                                {0.0f, 0.0f, 1.0f},  {-1.0f, 0.0f, 0.0f},
                                                {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}};
  for (uint32_t i = 0; i < BoxShape::kFaces; i++) {
    BoxFace& face = box->faces[i];
    face.direction.x = kNormals[i][0];
    face.direction.y = kNormals[i][1];
    face.direction.z = kNormals[i][2];
    face.distance = float(Dot(g, &face.direction, i < 3 ? high : low));
  }
  for (u32_be& word : box->cache) {
    word = 0;
  }
  for (uint32_t i = 0; i < 3; i++) {
    t->axis = Vector{i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f, 0.0f};
    VectorCopy(g, &box->shape.axes[i], &t->axis);
  }
}

// BoxShape::Place: `from` (in its own space) placed by the matrix.
void game::BoxPlace(Guest& g, BoxShape* box, const Matrix* matrix, BoxShape* from) {
  g.CallVirtual(from, kShapeType);  // Unused.
  struct Temporaries {
    Vector row, point;
  };
  GuestFrame<Temporaries> t(g);
  VectorCopy(g, &box->half_extents, &from->half_extents);
  VectorCopy(g, &box->inverse_half_extents, &from->inverse_half_extents);
  TransformPoint(g, &t->point, matrix, &from->shape.center);
  VectorCopy(g, &box->shape.center, &t->point);
  for (uint32_t i = 0; i < BoxShape::kCorners; i++) {
    TransformPoint(g, &t->point, matrix, &from->corners[i]);
    VectorCopy(g, &box->corners[i], &t->point);
  }
  const Vector* rows[3] = {&matrix->right, &matrix->up, &matrix->forward};
  for (uint32_t i = 0; i < 3; i++) {
    t->row = Direction(*rows[i]);
    VectorCopy(g, &box->faces[i].direction, &t->row);
    box->faces[i].distance = float(Dot(g, &box->faces[i].direction, &box->corners[0]));
  }
  for (uint32_t i = 0; i < 3; i++) {
    Scaled(g, &t->point, &box->faces[i].direction, -1.0);
    VectorCopy(g, &box->faces[i + 3].direction, &t->point);
    Scalar(g);
    box->faces[i + 3].distance =
        MulSub(Axis(box->half_extents, i), 2.0f, box->faces[i].distance);
  }
  for (uint32_t i = 0; i < 3; i++) {
    t->row = Direction(*rows[i]);
    VectorCopy(g, &box->shape.axes[i], &t->row);
  }
}

// BoxShape::BoxShape(const&)
void game::BoxCopy(Guest& g, BoxShape* to, const BoxShape* from) {
  CopyShape(g, &to->shape, &from->shape);
  to->shape.vtable = kBoxShapeVtable;
  to->half_extents = from->half_extents;
  to->inverse_half_extents = from->inverse_half_extents;
  for (int i = 0; i < 4; i++) {
    to->cache[i] = from->cache[i];
  }
  Memcpy(g, to->corners, from->corners, sizeof(to->corners));
  Memcpy(g, to->faces, from->faces, sizeof(to->faces));
}

// BoxShape::LowerCorner: of the axis' two corners (bit 1 flipped), the lower in y.
Vector* game::BoxLowerCorner(BoxShape* box, uint32_t axis) {
  const uint32_t first = *guest::Element<u32_be>(kAxisCorners, axis);
  const uint32_t second = first ^ 2;
  const uint32_t corners = AddressOf(box->corners);
  const float a = guest::Element<Vector>(corners, first)->y;
  const float b = guest::Element<Vector>(corners, second)->y;
  return guest::Element<Vector>(corners, a < b ? first : second);
}

// BoxShape::FaceDistance
float game::BoxFaceDistance(Guest& g, BoxShape* box, uint32_t face, const Vector* point) {
  BoxFace* side = guest::Element<BoxFace>(AddressOf(box->faces), face);
  const float along = float(Dot(g, &side->direction, point));
  return along - side->distance;
}

// CollisionShape::SetUp: memory 0 allocates.
void game::CollisionShapeSetUp(Guest& g, CollisionShape* record, Shape* shape,
                               const Matrix* matrix, uint32_t memory) {
  for (ptr<Shape>* placed : {&record->previous, &record->current}) {
    if (Shape* copy = *placed) {
      g.CallVirtual(copy, kShapeDelete, 1u);
      *placed = nullptr;
    }
  }
  record->previous.address = g.CallVirtual(shape, kShapeClone, memory);
  record->current.address = g.CallVirtual(shape, kShapeClone, memory);
  g.CallVirtual(record->previous.get(), kShapePlace, matrix, shape);
  g.CallVirtual(record->current.get(), kShapePlace, matrix, shape);
  record->shape = shape;
  SetIdentity(g, &record->motion);
  record->bottom_lowering = 0.0f;
  CollisionShapeUpdateBounds(record);
}

// CollisionShape::Place: swaps the copies and places the new current one. A
// box with bottom_lowering is placed from a copy with its low corner lowered.
void game::CollisionShapePlace(Guest& g, CollisionShape* record, const Matrix* matrix) {
  const uint32_t was_previous = record->previous.address;
  record->previous.address = record->current.address;
  record->current.address = was_previous;
  const uint32_t type = g.CallVirtual(record->current.get(), kShapeType);
  Scalar(g);
  if (type == kBoxType && record->bottom_lowering != 0.0f) {
    GuestFrame<BoxShape> lowered(g);
    BoxShape* box = lowered.get();
    BoxCopy(g, box, AsBox(record->shape));
    Scalar(g);
    box->corners[7].y = box->corners[7].y - record->bottom_lowering;
    BoxSetCorners(g, box, &box->corners[7], &box->corners[0]);
    g.CallVirtual(record->current.get(), kShapePlace, matrix, box);
    box->shape.vtable = kShapeVtable;  // Its destructor's effect.
  } else {
    g.CallVirtual(record->current.get(), kShapePlace, matrix, record->shape.get());
  }
  g.CallVirtual(record->current.get(), kShapeCopyCache, record->previous.get());
  UpdateMotion(g, record);
  CollisionShapeUpdateBounds(record);
}

// CollisionShape::Translate
void game::CollisionShapeTranslate(Guest& g, CollisionShape* record, const Vector* offset) {
  g.CallVirtual(record->current.get(), kShapeTranslate, offset);
  UpdateMotionPosition(g, record);
  CollisionShapeUpdateBounds(record);
}

// CollisionShape::UpdateBounds
void game::CollisionShapeUpdateBounds(CollisionShape* record) {
  const Vector& previous = record->previous->center;
  const Vector& current = record->current->center;
  const float radius = record->shape->radius;
  auto axis = [radius](float a, float b, f32_be& low, f32_be& high) {
    if (a < b) {
      low = a - radius;
      high = b + radius;
    } else {
      low = b - radius;
      high = a + radius;
    }
  };
  axis(previous.x, current.x, record->bounds_low.x, record->bounds_high.x);
  axis(previous.y, current.y, record->bounds_low.y, record->bounds_high.y);
  axis(previous.z, current.z, record->bounds_low.z, record->bounds_high.z);
}

// CollisionPair::NextCheckTime: when the bounding spheres could meet at both
// bodies' max speeds.
float game::CollisionPairNextCheckTime(Guest& g, CollisionPair* pair) {
  Scalar(g);
  const float step = *At<f32_be>(kWorldStep);
  const float clock = *At<f32_be>(kWorldClock);
  CollisionObject* a = pair->a;
  CollisionObject* b = pair->b;
  if (a->unknown_272 || b->unknown_272 || a->unknown_276 || b->unknown_276) {
    return clock + step;
  }
  const float speed_a = MaxSpeed(g, a->body);
  const float speeds = MaxSpeed(g, b->body) + speed_a;
  if (speeds == 0.0f) {
    return clock + step;
  }
  GuestFrame<Vector> between(g);
  const Vector* center_b = &b->shape.current->center;
  const Vector* center_a = &a->shape.current->center;
  Difference(g, between.get(), center_a, center_b);
  const float distance = float(Length(g, between.get()));
  const float radius_a = a->template_shape->radius;
  const float radii = b->template_shape->radius + radius_a;
  const float gap = distance - radii;
  const float time = gap / speeds;
  return time + clock;
}

// CollisionPair::Solve: stops early when one object doesn't push out of the
// other or the boxes come apart.
bool game::CollisionPairSolve(Guest& g, CollisionPair* pair) {
  // The original's frame: the push-out direction at +80, its temporaries at
  // +96 and +112, the query at +128.
  guest::StackFrame frame(g.ctx, 1632);
  Vector* direction = At<Vector>(frame.Local(80));
  Query* query = At<Query>(frame.Local(128));
  ConstructQuery(query);
  query->shape_a = &pair->a->shape;
  query->shape_b = &pair->b->shape;
  if (QuerySeparated(g, query, &pair->separating_faces)) {
    return false;
  }
  bool touched = false;
  for (int i = 0; i < 10 && QueryFindImpact(g, query); i++) {
    Respond(g, pair->a, pair->b, &query->contact);
    touched = true;
    if (!PushesBothWays(pair->a, pair->b) || QuerySeparatedAfterMove(g, query)) {
      return true;
    }
  }
  PushOutDirection(g, pair->a, pair->b, direction, At<Vector>(frame.Local(112)),
                   At<Vector>(frame.Local(96)));
  for (int i = 0; i < 3 && QueryFindPushOut(g, query, direction); i++) {
    Respond(g, pair->a, pair->b, &query->contact);
    touched = true;
    if (!PushesBothWays(pair->a, pair->b) || QuerySeparatedAfterMove(g, query)) {
      return true;
    }
  }
  return touched;
}

// --- Overrides

// --- Spheres, the other shapes' tests and the flat ground
//
// The base shape is a sphere about its center. The game only makes boxes, so
// these run only for a shape some code makes by hand; they're kept as the
// game has them.

namespace {

constexpr float kSmallestSquare = 1e-6f;   // The sweeps' smallest squared motion.
constexpr float kFaceGapMinimum = 1e-5f;   // Smaller gap changes cross no face.

// -(a * b - c), rounded once.
float NegMulSub(float a, float b, float c) { return -float(std::fma(double(a), double(b), -double(c))); }

// The original's own frame, for records its virtual calls are handed: each
// local at the original's offset.
class OriginalFrame {
 public:
  OriginalFrame(Guest& g, uint32_t size) : frame_(g.ctx, size) {}
  template <typename T>
  T* Local(uint32_t offset) const {
    return At<T>(frame_.Local(offset));
  }

 private:
  guest::StackFrame frame_;
};

Vector* CornerAt(Guest& g, Shape* shape, uint32_t corner) {
  return At<Vector>(g.CallVirtual(shape, game::kShapeCorner, corner));
}
BoxFace* FaceAt(Guest& g, Shape* shape, uint32_t face) {
  return At<BoxFace>(g.CallVirtual(shape, game::kShapeFace, face));
}
uint32_t CornerCount(Guest& g, Shape* shape) { return g.CallVirtual(shape, game::kShapeCornerCount); }
uint32_t FaceCount(Guest& g, Shape* shape) { return g.CallVirtual(shape, game::kShapeFaceCount); }
uint32_t EdgeCount(Guest& g, Shape* shape) { return g.CallVirtual(shape, game::kShapeEdgeCount); }

// The previous and current placements, as Query's sphere tests read them.
Shape* PreviousOf(CollisionShape* record) { return record->previous; }
Shape* CurrentOf(CollisionShape* record) { return record->current; }

// The times (through `motion`, 0 to 1) a point starting at `offset` from a
// sphere's center is on the sphere: false when it never is. The factors are
// a = |motion|^2 (at least 1e-6), b = 2 motion . offset, c = |offset|^2 - r^2.
bool SphereCrossings(const Vector& motion, const Vector& offset, float radius, float* enter,
                     float* leave) {
  float a = game::vec::Dot(motion, motion);
  const float b = game::vec::Dot(motion, offset) * 2.0f;
  const float c = NegMulSub(radius, radius, game::vec::Dot(offset, offset));
  const float discriminant = MulSub(b, b, c * a * 4.0f);
  if (discriminant < 0.0f) {
    return false;
  }
  const float root = game::vec::Sqrt(double(discriminant));
  if (a < kSmallestSquare) {
    a = kSmallestSquare;
  }
  const float half_over_a = 0.5f / a;
  *enter = (-b - root) * half_over_a;
  *leave = (root - b) * half_over_a;
  return true;
}

// Whether a crossing pair misses the 0 to 1 span: both before it or both after.
bool MissesSpan(float enter, float leave) {
  return (enter < 0.0f && leave < 0.0f) || (enter > 1.0f && leave > 1.0f);
}

// Shape::SegmentHits (slot 7): where start -> end passes through the sphere.
bool SphereSegmentHits(Shape* sphere, SegmentHit* hit, const Vector* start, const Vector* end) {
  Vector offset;
  game::vec::Difference(offset, *start, sphere->center);
  Vector motion;
  game::vec::Difference(motion, *end, *start);
  float enter = 0.0f;
  float leave = 0.0f;
  if (!SphereCrossings(motion, offset, sphere->radius, &enter, &leave) ||
      MissesSpan(enter, leave)) {
    return false;
  }
  hit->enter = enter;
  hit->leave = leave;
  hit->enter_face = -1;
  hit->leave_face = -1;
  return true;
}

// BoxShape::Contains (slot 8): the point inside every face.
bool BoxContains(BoxShape* box, const Vector* point) {
  for (const BoxFace& face : box->faces) {
    if (game::vec::Dot(*point, face.direction) > face.distance) {
      return false;
    }
  }
  return true;
}

// BoxShape::SegmentHits (slot 7): the segment must cross exactly two faces
// within the box, one of them within 0 to 1.
bool BoxSegmentHits(BoxShape* box, SegmentHit* hit, const Vector* start, const Vector* end) {
  for (const BoxFace& face : box->faces) {
    if (game::vec::Dot(*start, face.direction) < face.distance) {
      continue;
    }
    if (game::vec::Dot(*end, face.direction) > face.distance) {
      return false;  // Both ends beyond this face.
    }
  }
  Vector motion;
  game::vec::Difference(motion, *end, *start);
  uint32_t crossings = 0;
  int32_t first_face = 0;
  int32_t second_face = 0;
  float first = 0.0f;
  float second = 0.0f;
  for (uint32_t i = 0; i < BoxShape::kFaces; i++) {
    const BoxFace& face = box->faces[i];
    const float along = game::vec::Dot(motion, face.direction);
    if (along == 0.0f) {
      continue;
    }
    const float t = (face.distance - game::vec::Dot(*start, face.direction)) / along;
    Vector step;
    game::vec::Scaled(step, motion, double(t));
    Vector point;
    game::vec::Sum(point, *start, step);
    bool inside = true;
    for (uint32_t j = 0; j < BoxShape::kFaces; j++) {
      if (j != i && game::vec::Dot(point, box->faces[j].direction) > box->faces[j].distance) {
        inside = false;
        break;
      }
    }
    if (!inside) {
      continue;
    }
    if (crossings == 0) {
      first_face = int32_t(i);
      first = t;
    } else {
      second_face = int32_t(i);
      second = t;
    }
    crossings++;
  }
  if (crossings != 2 || MissesSpan(first, second)) {
    return false;
  }
  if (!(first < second)) {
    hit->enter = second;
    hit->enter_face = second_face;
    hit->leave = first;
    hit->leave_face = first_face;
  } else {
    hit->enter = first;
    hit->enter_face = first_face;
    hit->leave = second;
    hit->leave_face = second_face;
  }
  return true;
}

// BoxShape::Bounds: the sums of the faces' planes, +x +y +z faces for the high
// corner and the others for the low one.
void BoxBounds(BoxShape* box, Vector* low, Vector* high) {
  Vector part;
  game::vec::Scaled(part, box->faces[kFacePlusX].direction, box->faces[kFacePlusX].distance);
  *high = part;
  game::vec::Scaled(part, box->faces[kFacePlusY].direction, box->faces[kFacePlusY].distance);
  game::vec::AddTo(*high, part);
  game::vec::Scaled(part, box->faces[kFacePlusZ].direction, box->faces[kFacePlusZ].distance);
  game::vec::AddTo(*high, part);
  game::vec::Scaled(part, box->faces[kFaceMinusX].direction, box->faces[kFaceMinusX].distance);
  *low = part;
  game::vec::Scaled(part, box->faces[kFaceMinusY].direction, box->faces[kFaceMinusY].distance);
  game::vec::AddTo(*low, part);
  game::vec::Scaled(part, box->faces[kFaceMinusZ].direction, box->faces[kFaceMinusZ].distance);
  game::vec::AddTo(*low, part);
}

// The corners and face distances from the center, the half extents and the
// faces' directions.
void PlaceCornersAndFaces(BoxShape* box) {
  const Vector& x = box->faces[kFacePlusX].direction;
  const Vector& y = box->faces[kFacePlusY].direction;
  const Vector& z = box->faces[kFacePlusZ].direction;
  Vector along_x, along_y, along_z, partial, partial_2;
  game::vec::Scaled(along_z, z, box->half_extents.z);
  game::vec::Scaled(along_y, y, box->half_extents.y);
  game::vec::Scaled(along_x, x, box->half_extents.x);
  Vector low;
  game::vec::Difference(partial, box->shape.center, along_x);
  game::vec::Difference(partial_2, partial, along_y);
  game::vec::Difference(low, partial_2, along_z);
  game::vec::Scaled(along_z, z, box->half_extents.z);
  game::vec::Scaled(along_y, y, box->half_extents.y);
  game::vec::Scaled(along_x, x, box->half_extents.x);
  Vector high;
  game::vec::Sum(partial, box->shape.center, along_x);
  game::vec::Sum(partial_2, partial, along_y);
  game::vec::Sum(high, partial_2, along_z);
  for (uint32_t i = 0; i < BoxShape::kCorners; i++) {
    Vector& corner = box->corners[i];
    corner.x = (i & 1) ? low.x : high.x;
    corner.y = (i & 2) ? low.y : high.y;
    corner.z = (i & 4) ? low.z : high.z;
  }
  for (uint32_t i = 0; i < 3; i++) {
    box->faces[i].distance = game::vec::Dot(box->faces[i].direction, high);
  }
  for (uint32_t i = 3; i < BoxShape::kFaces; i++) {
    box->faces[i].distance = game::vec::Dot(box->faces[i].direction, low);
  }
}

// BoxShape::SetHalfExtents: the bounding radius, the extents and their
// inverses, then the corners and faces.
void BoxSetHalfExtents(BoxShape* box, const Vector* extents) {
  box->shape.radius = game::vec::Length(*extents);
  box->half_extents = *extents;
  box->inverse_half_extents.x = 1.0f / box->half_extents.x;
  box->inverse_half_extents.y = 1.0f / box->half_extents.y;
  box->inverse_half_extents.z = 1.0f / box->half_extents.z;
  PlaceCornersAndFaces(box);
}

// BoxShape::SetSize (slot 1): a cube.
void BoxSetSize(BoxShape* box, float half_size) {
  const Vector extents{half_size, half_size, half_size, 0.0f};
  BoxSetHalfExtents(box, &extents);
}

// BoxShape::SetCenter (slot 2).
void BoxSetCenter(BoxShape* box, const Vector* center) {
  box->shape.center = *center;
  PlaceCornersAndFaces(box);
}

// BoxShape::MoveCenter (slot 3): the center through the pose, and the half
// extents grown to hold the pose's rotation of the box.
void BoxMoveCenter(Guest& g, BoxShape* box, game::ScaledPose* pose) {
  OriginalFrame frame(g, 256);
  Scalar(g);
  Vector moved;
  game::PoseTransformPoint(moved, *pose, box->shape.center);
  box->shape.center = moved;
  Vector* along_x = frame.Local<Vector>(80);
  Vector* along_y = frame.Local<Vector>(96);
  Vector* along_z = frame.Local<Vector>(112);
  Vector* turned_x = frame.Local<Vector>(176);
  Vector* turned_y = frame.Local<Vector>(144);
  Vector* turned_z = frame.Local<Vector>(160);
  *along_x = Vector{box->half_extents.x, 0.0f, 0.0f, 0.0f};
  g.Call(sub_82291A10, turned_x, pose, along_x);  // ScaledPose::Rotate
  *along_y = Vector{0.0f, box->half_extents.y, 0.0f, 0.0f};
  g.Call(sub_82291A10, turned_y, pose, along_y);
  *along_z = Vector{0.0f, 0.0f, box->half_extents.z, 0.0f};
  g.Call(sub_82291A10, turned_z, pose, along_z);
  Scalar(g);
  Vector extents;
  extents.w = 0.0f;
  extents.x = (std::fabs(float(turned_z->x)) + std::fabs(float(turned_y->x))) +
              std::fabs(float(turned_x->x));
  extents.y = (std::fabs(float(turned_z->y)) + std::fabs(float(turned_y->y))) +
              std::fabs(float(turned_x->y));
  extents.z = (std::fabs(float(turned_z->z)) + std::fabs(float(turned_y->z))) +
              std::fabs(float(turned_x->z));
  BoxSetHalfExtents(box, &extents);
}

// BoxShape::SetScaledFrom (slot 6): this box set to another's bounds scaled.
void BoxSetScaledFrom(Guest& g, BoxShape* box, BoxShape* from, double scale) {
  Vector low, high;
  low.w = 0.0f;
  high.w = 0.0f;
  BoxBounds(from, &low, &high);
  Vector scaled_high, scaled_low;
  game::vec::Scaled(scaled_high, high, scale);
  game::vec::Scaled(scaled_low, low, scale);
  game::BoxSetCorners(g, box, &scaled_low, &scaled_high);
}

// The flat ground's surface: no surface kind, up everywhere, height y.
constexpr uint32_t kFlatGroundUp = 0x826281D0;  // Writable: the world's up vector.

// FlatGround::Ground: r3 the ground (not read).
bool FlatGroundProbe(game::GroundResult* result, const Vector* point) {
  result->normal = *At<Vector>(kFlatGroundUp);
  result->surface = game::GroundResult::kNoSurface;
  result->depth = point->y;
  result->position = nullptr;
  return true;
}

// FlatGround::GroundWithoutKind: the probe with the surface kind bits cleared.
bool FlatGroundProbeBare(game::GroundResult* result, const Vector* point) {
  if (!FlatGroundProbe(result, point)) {
    return false;
  }
  result->surface = result->surface & 0x80FFFFFFu;
  return true;
}

// FlatGround::PushOut: the deepest point of the shape below the ground sets
// the hit; true (with 0.01 added to the depth) when anything was below.
bool FlatGroundPushOut(Guest& g, game::CollisionHit* hit, Shape* shape) {
  Scalar(g);
  hit->depth = 0.0f;
  const uint32_t type = g.CallVirtual(shape, game::kShapeType);
  Scalar(g);
  if (type == 1) {
    for (uint32_t i = 0; i < CornerCount(g, shape); i++) {
      game::GroundResult result;
      result.normal.w = 0.0f;
      result.normal_again.w = 0.0f;
      g.CallVirtual(shape, game::kShapeTrackPosition, i);  // The flat ground doesn't use it.
      FlatGroundProbe(&result, CornerAt(g, shape, i));
      Scalar(g);
      if (-result.depth > hit->depth) {
        hit->normal = result.normal;
        hit->depth = -result.depth;
        hit->point = *CornerAt(g, shape, i);
        hit->surface = result.surface;
      }
      g.CallVirtual(shape, game::kShapeSetTrackPosition, i, result.position);
    }
  } else if (type == game::kBoxType) {
    BoxShape* box = AsBox(shape);
    for (uint32_t i = 0; i < 4; i++) {
      game::GroundResult result;
      result.normal.w = 0.0f;
      result.normal_again.w = 0.0f;
      const Vector* corner = game::BoxLowerCorner(box, i);
      g.CallVirtual(shape, game::kShapeTrackPosition, i);
      FlatGroundProbe(&result, corner);
      Scalar(g);
      if (-result.depth > hit->depth) {
        hit->normal = result.normal;
        hit->depth = -result.depth;
        hit->point = *corner;
        hit->surface = result.surface;
      }
      g.CallVirtual(shape, game::kShapeSetTrackPosition, i, result.position);
    }
  } else {
    game::GroundResult result;
    result.normal.w = 0.0f;
    result.normal_again.w = 0.0f;
    FlatGroundProbe(&result, &shape->center);
    const float depth = shape->radius - result.depth;
    if (depth > hit->depth) {
      hit->normal = result.normal;
      hit->depth = depth;
      hit->point = shape->center;
      hit->point.z = hit->point.z - shape->radius;
      hit->surface = result.surface;
    }
  }
  if (!(hit->depth > 0.0f)) {
    return false;
  }
  hit->depth = hit->depth + 0.01f;
  return true;
}

// Query::SpheresSeparatedAfterMove: the spheres' paths never come within
// their radii during the tick; else the time they first do.
bool SpheresSeparatedAfterMove(Guest& g, Query* query) {
  Shape* previous_a = PreviousOf(query->shape_a);
  Shape* current_a = CurrentOf(query->shape_a);
  Shape* previous_b = PreviousOf(query->shape_b);
  Shape* current_b = CurrentOf(query->shape_b);
  Scalar(g);
  const float radius_a = previous_a->radius;
  const float radii = previous_b->radius + radius_a;
  Vector was, now, motion;
  game::vec::Difference(was, previous_b->center, previous_a->center);
  game::vec::Difference(now, current_b->center, current_a->center);
  game::vec::Difference(motion, now, was);
  float enter = 0.0f;
  float leave = 0.0f;
  if (!SphereCrossings(motion, was, radii, &enter, &leave) || MissesSpan(enter, leave)) {
    return true;
  }
  query->contact.sweep_time = enter;
  return false;
}

// Query::SpheresImpact (the impact tests' sphere and sphere): the contact at
// the sweep's time, between the centers.
void SpheresImpact(Guest& g, Query* query) {
  Shape* previous_a = PreviousOf(query->shape_a);
  Shape* current_a = CurrentOf(query->shape_a);
  Shape* previous_b = PreviousOf(query->shape_b);
  Shape* current_b = CurrentOf(query->shape_b);
  Scalar(g);
  const float time = query->contact.sweep_time;
  if (time < 0.0f || query->contact.time < time) {
    return;
  }
  Vector was, now, motion;
  game::vec::Difference(was, previous_b->center, previous_a->center);
  game::vec::Difference(now, current_b->center, current_a->center);
  game::vec::Difference(motion, now, was);
  Vector a, b;
  game::vec::Lerp(a, previous_a->center, current_a->center, double(query->contact.sweep_time));
  game::vec::Lerp(b, previous_b->center, current_b->center, double(query->contact.sweep_time));
  Vector normal;
  game::vec::Difference(normal, a, b);
  if (game::vec::Dot(normal, normal) == 0.0f) {
    normal.x = 0.0f;
    normal.y = 1.0f;
    normal.z = 0.0f;
  }
  game::vec::NormalizeSelf(normal);
  const float speed = game::vec::Length(motion);  // How far they closed in the tick.
  const float at = query->contact.sweep_time;
  Vector sum, middle;
  game::vec::Sum(sum, a, b);
  game::vec::Scaled(middle, sum, 0.5);
  SetContact(g, &query->contact, &middle, &normal, double((1.0f - at) * speed), double(at));
}

// Query::SpheresPushOut (the push-out tests' sphere and sphere): apart along
// the centers' line (+z when they share a center).
void SpheresPushOut(Guest& g, Query* query) {
  Shape* a = CurrentOf(query->shape_a);
  Shape* b = CurrentOf(query->shape_b);
  Scalar(g);
  Vector apart;
  game::vec::Difference(apart, a->center, b->center);
  const float distance_squared = game::vec::Dot(apart, apart);
  const float radii = b->radius + a->radius;
  if (distance_squared > radii * radii) {
    return;
  }
  const float distance = game::vec::Sqrt(double(distance_squared));
  Vector normal;
  normal.w = 0.0f;
  if (distance < 0.001f) {
    normal = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  } else {
    Vector scaled;
    game::vec::Scaled(scaled, apart, double(1.0f / distance));
    normal = scaled;
  }
  Vector sum, middle;
  game::vec::Sum(sum, a->center, b->center);
  game::vec::Scaled(middle, sum, 0.5);
  SetContact(g, &query->contact, &middle, &normal, double(radii - distance), 0.0);
}

// Each face's gap before and after the tick (Query::FacesImpact and
// SphereFacesImpact); the frame holds up to this many.
struct FaceGaps {
  float before;
  float after;
};

// The faces a point crosses into during the tick: the crossing time on each
// face it was outside and is now inside, kept when every face is behind it
// then (as the game checks it, by that face's own gaps). Sets the contact for
// each such crossing earlier than the contact's.
template <typename ContactAt>
void FaceCrossings(Guest& g, Query* query, Shape* previous_b, Shape* current_b,
                   const std::vector<FaceGaps>& gaps, ContactAt contact_at) {
  for (uint32_t j = 0; j < FaceCount(g, previous_b); j++) {
    const float after = gaps[j].after;
    if (after > 0.0f) {
      continue;
    }
    const float before = gaps[j].before;
    const float span = before - after;
    if (std::fabs(span) < kFaceGapMinimum) {
      continue;
    }
    const float time = before / span;
    bool behind_all = true;
    for (uint32_t k = 0; k < FaceCount(g, previous_b); k++) {
      if (k == j) {
        continue;
      }
      // FaceGapAt (sub_82292038) is asked about this face's gaps each time.
      g.ctx.f1.f64 = double(time);
      g.ctx.f2.f64 = double(before);
      g.ctx.f3.f64 = double(after);
      g.Call(sub_82292038);
      Scalar(g);
      if (float(g.ctx.f1.f64) > 0.0f) {
        behind_all = false;
      }
    }
    if (!behind_all) {
      continue;
    }
    if (!(time < 1.0f) || !(time < query->contact.time) || !(time > -1.0f)) {
      continue;
    }
    BoxFace* face = FaceAt(g, current_b, j);
    Vector point;
    contact_at(point, time);
    SetContact(g, &query->contact, &point, &face->direction, double(-after), double(time));
  }
}

// Query::CornersFacesImpact: each corner of A against B's faces.
void CornersFacesImpact(Guest& g, Query* query) {
  Shape* previous_a = PreviousOf(query->shape_a);
  Shape* current_a = CurrentOf(query->shape_a);
  Shape* previous_b = PreviousOf(query->shape_b);
  Shape* current_b = CurrentOf(query->shape_b);
  FaceCount(g, previous_b);  // Asked and not used.
  std::vector<FaceGaps> gaps;
  for (uint32_t i = 0; i < CornerCount(g, previous_a); i++) {
    const Vector was = *CornerAt(g, previous_a, i);
    const Vector now = *CornerAt(g, current_a, i);
    bool outside_throughout = false;
    for (uint32_t j = 0; j < FaceCount(g, previous_b); j++) {
      if (gaps.size() <= j) {
        gaps.resize(j + 1);
      }
      const BoxFace* face = FaceAt(g, previous_b, j);
      Scalar(g);
      const float before_along = game::vec::Dot(was, face->direction);
      face = FaceAt(g, previous_b, j);
      gaps[j].before = before_along - face->distance;
      face = FaceAt(g, current_b, j);
      Scalar(g);
      const float after_along = game::vec::Dot(now, face->direction);
      face = FaceAt(g, current_b, j);
      gaps[j].after = after_along - face->distance;
      if (gaps[j].before > 0.0f && gaps[j].after > 0.0f) {
        outside_throughout = true;
        break;
      }
    }
    if (outside_throughout) {
      continue;
    }
    FaceCrossings(g, query, previous_b, current_b, gaps, [&](Vector& point, float time) {
      game::vec::Lerp(point, was, now, double(time));
    });
  }
}

// Query::SphereFacesImpact: sphere A against B's faces; A's radius off each
// gap.
void SphereFacesImpact(Guest& g, Query* query) {
  Shape* previous_a = PreviousOf(query->shape_a);
  Shape* current_a = CurrentOf(query->shape_a);
  Shape* previous_b = PreviousOf(query->shape_b);
  Shape* current_b = CurrentOf(query->shape_b);
  FaceCount(g, previous_b);  // Asked and not used.
  std::vector<FaceGaps> gaps;
  for (uint32_t j = 0; j < FaceCount(g, previous_b); j++) {
    gaps.resize(j + 1);
    const BoxFace* face = FaceAt(g, previous_b, j);
    Scalar(g);
    const float before_along = game::vec::Dot(previous_a->center, face->direction);
    face = FaceAt(g, previous_b, j);
    gaps[j].before = (before_along - face->distance) - previous_a->radius;
    face = FaceAt(g, current_b, j);
    Scalar(g);
    const float after_along = game::vec::Dot(current_a->center, face->direction);
    face = FaceAt(g, current_b, j);
    gaps[j].after = (after_along - face->distance) - current_a->radius;
    if (gaps[j].before > 0.0f && gaps[j].after > 0.0f) {
      return;
    }
  }
  FaceCrossings(g, query, previous_b, current_b, gaps, [&](Vector& point, float time) {
    game::vec::Lerp(point, previous_a->center, current_a->center, double(time));
  });
}

// Query::CornersPushOut: A's corners pushed out of B along the query's
// direction, over and over while any is inside; the contact is the whole push.
void CornersPushOut(Guest& g, Query* query) {
  Shape* a = CurrentOf(query->shape_a);
  Shape* b = CurrentOf(query->shape_b);
  OriginalFrame frame(g, 272);
  Vector* push = frame.Local<Vector>(80);
  Vector* corner = frame.Local<Vector>(96);
  Scalar(g);
  game::vec::Scaled(*push, query->contact.push_direction, query->contact.depth);
  bool pushed = false;
  int32_t pushed_corner = -1;
  bool any_inside = true;
  while (any_inside) {
    any_inside = false;
    for (uint32_t i = 0; i < CornerCount(g, a); i++) {
      const Vector* point = CornerAt(g, a, i);
      Scalar(g);
      game::vec::Sum(*corner, *point, *push);
      if (g.CallVirtual(b, game::kShapeContains, corner) == 0) {
        continue;
      }
      any_inside = true;
      float nearest = kNoPush;
      int32_t nearest_face = -1;
      float nearest_gap = 0.0f;
      for (uint32_t j = 0; j < FaceCount(g, b); j++) {
        const BoxFace* face = FaceAt(g, b, j);
        Scalar(g);
        const float along = game::vec::Dot(query->direction, face->direction);
        if (!(along > 0.0f)) {
          continue;
        }
        face = FaceAt(g, b, j);
        const BoxFace* same_face = FaceAt(g, b, j);
        Scalar(g);
        const float gap = face->distance - game::vec::Dot(*corner, same_face->direction);
        const float distance = gap / along;
        if (nearest > distance) {
          nearest = distance;
          nearest_face = int32_t(j);
          nearest_gap = gap;
          pushed_corner = int32_t(i);
        }
      }
      if (nearest_face < 0) {
        continue;
      }
      const BoxFace* face = FaceAt(g, b, uint32_t(nearest_face));
      Scalar(g);
      Vector step;
      game::vec::Scaled(step, face->direction, double(nearest_gap + kContactSlop));
      game::vec::AddTo(*push, step);
      pushed = true;
    }
  }
  if (!pushed) {
    return;
  }
  Scalar(g);
  const float length = game::vec::Length(*push);
  Vector normal;
  game::vec::Scaled(normal, *push, double(1.0f / length));
  // The game takes B's corner of the pushed corner's number.
  const Vector* position = CornerAt(g, b, uint32_t(pushed_corner));
  SetContact(g, &query->contact, position, &normal, double(length), 0.0);
}

// Query::EdgesPushOut: A's edges pushed off B's edges they pass through,
// along their common perpendicular, over and over while any pushes.
void EdgesPushOut(Guest& g, Query* query) {
  Shape* a = CurrentOf(query->shape_a);
  Shape* b = CurrentOf(query->shape_b);
  OriginalFrame frame(g, 448);
  Vector* across = frame.Local<Vector>(80);
  Vector* push = frame.Local<Vector>(96);
  Vector* b_start = frame.Local<Vector>(112);
  SegmentHit* hit = frame.Local<SegmentHit>(128);
  Vector* a_start = frame.Local<Vector>(144);
  Vector* b_end = frame.Local<Vector>(160);
  Vector* best_normal = frame.Local<Vector>(176);
  Vector* a_end = frame.Local<Vector>(192);
  Vector* best_point = frame.Local<Vector>(208);
  Scalar(g);
  game::vec::Scaled(*push, query->contact.push_direction, query->contact.depth);
  bool pushed = false;
  best_point->w = 0.0f;
  for (;;) {
    best_normal->w = 0.0f;
    float nearest = kNoPush;
    float best_gap = 0.0f;
    for (uint32_t i = 0; i < EdgeCount(g, a); i++) {
      const Vector* start = CornerAt(g, a, g.CallVirtual(a, game::kShapeEdgeStart, i));
      Scalar(g);
      game::vec::Sum(*a_start, *start, *push);
      const Vector* end = CornerAt(g, a, g.CallVirtual(a, game::kShapeEdgeEnd, i));
      Scalar(g);
      game::vec::Sum(*a_end, *end, *push);
      if (g.CallVirtual(b, game::kShapeSegmentHits, hit, a_start, a_end) == 0) {
        continue;
      }
      for (uint32_t j = 0; j < EdgeCount(g, b); j++) {
        *b_start = *CornerAt(g, b, g.CallVirtual(b, game::kShapeEdgeStart, j));
        *b_end = *CornerAt(g, b, g.CallVirtual(b, game::kShapeEdgeEnd, j));
        if (g.CallVirtual(a, game::kShapeSegmentHits, hit, b_start, b_end) == 0) {
          continue;
        }
        Scalar(g);
        Vector a_edge, b_edge;
        game::vec::Difference(a_edge, *a_end, *a_start);
        game::vec::Difference(b_edge, *b_end, *b_start);
        game::vec::Cross(*across, a_edge, b_edge);
        if (game::vec::Dot(*across, *across) == 0.0f) {
          continue;
        }
        game::vec::NormalizeSelf(*across);
        const Vector* outward = At<Vector>(g.CallVirtual(b, game::kShapeFaceDirection, j));
        Scalar(g);
        if (game::vec::Dot(*across, *outward) > 0.0f) {
          Vector flipped;
          game::vec::Scaled(flipped, *across, -1.0);
          *across = flipped;
        }
        Vector between;
        game::vec::Difference(between, *b_start, *a_start);
        const float gap = game::vec::Dot(between, *across);
        if (double(gap) < kMinimumEdgeGap) {
          continue;
        }
        const float along = game::vec::Dot(query->direction, *across);
        if (!(along > 0.0f)) {
          continue;
        }
        const float distance = gap / along;
        if (!(nearest > distance)) {
          continue;
        }
        nearest = distance;
        best_gap = gap;
        *best_normal = *across;
        Vector middle;
        game::vec::Lerp(middle, *b_start, *b_end, double((hit->leave + hit->enter) * 0.5f));
        *best_point = middle;
      }
    }
    if (!(best_gap > 0.0f)) {
      break;
    }
    Scalar(g);
    Vector step;
    game::vec::Scaled(step, *best_normal, double(best_gap));
    game::vec::AddTo(*push, step);
    pushed = true;
  }
  if (!pushed) {
    return;
  }
  Scalar(g);
  const float length = game::vec::Length(*push);
  Vector normal;
  game::vec::Scaled(normal, *push, double(1.0f / length));
  SetContact(g, &query->contact, best_point, &normal, double(length), 0.0);
}

// Query::SphereBoxPushOut: a sphere out of a box (`flip`: the sphere is B).
// The box grown by the sphere's radius must hold the sphere's center; the
// push is the shortest along the query's direction to its faces.
void SphereBoxPushOut(Guest& g, Query* query, bool flip) {
  CollisionShape* sphere_record = flip ? query->shape_b.get() : query->shape_a.get();
  CollisionShape* box_record = flip ? query->shape_a.get() : query->shape_b.get();
  Shape* sphere = CurrentOf(sphere_record);
  BoxShape* box = AsBox(game::CollisionShapeCurrent(g, box_record));
  const Vector* center = &sphere->center;
  Scalar(g);
  Vector apart;
  game::vec::Difference(apart, *center, box->shape.center);
  const float distance_squared = game::vec::Dot(apart, apart);
  const float sphere_radius = sphere->radius;
  const float reach = box->shape.radius + sphere_radius;
  if (distance_squared > reach * reach) {
    return;
  }
  // (The game also works out the direction apart here, and doesn't use it.)
  const Vector half = box->half_extents;
  Vector grown;
  grown.w = 0.0f;
  grown.x = (sphere_radius / half.x + 1.0f) * half.x;
  grown.y = (sphere_radius / half.y + 1.0f) * half.y;
  grown.z = (sphere_radius / half.z + 1.0f) * half.z;
  OriginalFrame frame(g, 864);
  BoxShape* big = frame.Local<BoxShape>(256);
  game::BoxCopy(g, big, AsBox(game::CollisionShapeCurrent(g, box_record)));
  BoxSetHalfExtents(big, &grown);
  if (BoxContains(big, center)) {
    Scalar(g);
    f32_be smallest = kNoPush;
    guest::i32_be face = -1;
    Vector along;  // The query's direction in the big box's unit box.
    along.w = 0.0f;
    along.x = big->inverse_half_extents.x * game::vec::Dot(big->faces[kFacePlusX].direction, query->direction);
    along.y = big->inverse_half_extents.y * game::vec::Dot(big->faces[kFacePlusY].direction, query->direction);
    along.z = big->inverse_half_extents.z * game::vec::Dot(big->faces[kFacePlusZ].direction, query->direction);
    // The center's place in the unit box, per axis.
    float position[3];
    for (uint32_t axis = 0; axis < 3; axis++) {
      const float plus = game::BoxFaceDistance(g, big, axis, center);
      const float twice = plus * 2.0f;
      const float minus = game::BoxFaceDistance(g, big, axis + 3, center);
      Scalar(g);
      position[axis] = 1.0f - twice / (minus + plus);
    }
    if (flip) {
      game::vec::ScaleBy(along, -1.0);
    }
    PushOutAlong(&smallest, &face, along.x, position[0], kFacePlusX, kFaceMinusX);
    PushOutAlong(&smallest, &face, along.y, position[1], kFacePlusY, kFaceMinusY);
    PushOutAlong(&smallest, &face, along.z, position[2], kFacePlusZ, kFaceMinusZ);
    if (smallest > 0.0f) {
      Vector unit_push;
      game::vec::Scaled(unit_push, along, double(float(smallest)));
      Vector along_x, along_y, along_z, partial, total;
      game::vec::Scaled(along_z, big->faces[kFacePlusZ].direction,
                        double(big->half_extents.z * unit_push.z));
      game::vec::Scaled(along_y, big->faces[kFacePlusY].direction,
                        double(big->half_extents.y * unit_push.y));
      game::vec::Scaled(along_x, big->faces[kFacePlusX].direction,
                        double(big->half_extents.x * unit_push.x));
      game::vec::Sum(partial, along_x, along_y);
      game::vec::Sum(total, partial, along_z);
      const float depth = game::vec::Length(total);
      if (depth > query->contact.depth) {
        const BoxFace* out = &big->faces[int32_t(face)];
        SetContact(g, &query->contact, center, &out->direction, double(depth), 0.0);
      }
    }
  }
  big->shape.vtable = kShapeVtable;  // Its destructor's effect.
}

}  // namespace

#define SBX_COLLISION_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

namespace game {

// CollisionShape::~CollisionShape
void CollisionShapeDestruct(Guest& g, CollisionShape* record) {
  for (guest::ptr<Shape>* placement : {&record->previous, &record->current}) {
    if (Shape* object = *placement) {
      g.CallVirtual(object, game::kShapeDelete, 1u);
      *placement = nullptr;
    }
  }
}

// CollisionShape::Previous
uint32_t CollisionShapePrevious(Guest& g, CollisionShape* record) {
  ShapeType(g, record);
  return record->previous.address;
}

// CollisionShape::Current: the original queries the type first and ignores it.
Shape* CollisionShapeCurrent(Guest& g, CollisionShape* record) {
  ShapeType(g, record);
  return record->current.get();
}

}  // namespace game

// Query::Query
extern "C" REX_FUNC(sub_820BD000) {
  SBX_COLLISION_FALLBACK(sub_820BD000)
  ConstructQuery(At<Query>(ctx.r3.u32));
}

// Shape::Shape
extern "C" REX_FUNC(sub_820BAE70) {
  SBX_COLLISION_FALLBACK(sub_820BAE70)
  ConstructShape(At<Shape>(ctx.r3.u32));
}

// BoxShape::BoxShape: r4, r5 the low and high corners.
extern "C" REX_FUNC(sub_820BAFD0) {
  SBX_COLLISION_FALLBACK(sub_820BAFD0)
  BoxShape* box = At<BoxShape>(ctx.r3.u32);
  ConstructBox(g, box, At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(box);
}

// BoxShape::SetCorners: r4, r5 the low and high corners. r3 is left as the
// original leaves it (axes[2]) for its virtual callers.
extern "C" REX_FUNC(sub_820B9840) {
  SBX_COLLISION_FALLBACK(sub_820B9840)
  BoxShape* box = At<BoxShape>(ctx.r3.u32);
  game::BoxSetCorners(g, box, At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(&box->shape.axes[2]);
}

// BoxShape::Place (slot 9): r4 the matrix, r5 the box to place. r3 as
// SetCorners leaves it.
extern "C" REX_FUNC(sub_820B9AB0) {
  SBX_COLLISION_FALLBACK(sub_820B9AB0)
  BoxShape* box = At<BoxShape>(ctx.r3.u32);
  game::BoxPlace(g, box, At<Matrix>(ctx.r4.u32), At<BoxShape>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(&box->shape.axes[2]);
}

// BoxShape::FaceDirection (slot 16): r4 the edge.
extern "C" REX_FUNC(sub_820B9D60) {
  SBX_COLLISION_FALLBACK(sub_820B9D60)
  ctx.r3.u64 = AddressOf(BoxFaceDirection(g, At<BoxShape>(ctx.r3.u32), ctx.r4.u32));
}

// BoxShape::BoxShape(const&)
extern "C" REX_FUNC(sub_820BB4D0) {
  SBX_COLLISION_FALLBACK(sub_820BB4D0)
  BoxShape* box = At<BoxShape>(ctx.r3.u32);
  game::BoxCopy(g, box, At<BoxShape>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(box);
}

// BoxShape::Clone (slot 5): r4 memory or 0.
extern "C" REX_FUNC(sub_820BB060) {
  SBX_COLLISION_FALLBACK(sub_820BB060)
  ctx.r3.u64 = CloneBox(g, At<BoxShape>(ctx.r3.u32), ctx.r4.u32);
}

// Shape::DeletingDestructor (slot 0): r4 the flags.
extern "C" REX_FUNC(sub_820BAF88) {
  SBX_COLLISION_FALLBACK(sub_820BAF88)
  Shape* shape = At<Shape>(ctx.r3.u32);
  DeleteShape(g, shape, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(shape);
}

// Box counts; the linker shares these with other classes' getters of the
// same constant.
#define SBX_CONSTANT_GETTER(address, value) \
  extern "C" REX_FUNC(sub_##address) {      \
    REX_FUNC_PROLOGUE();                    \
    if (!On()) {                            \
      __imp__sub_##address(ctx, base);      \
      return;                               \
    }                                       \
    ctx.r3.u64 = value;                     \
  }

SBX_CONSTANT_GETTER(82468988, BoxShape::kCorners)  // BoxShape::CornerCount
SBX_CONSTANT_GETTER(82469648, BoxShape::kFaces)    // BoxShape::FaceCount
SBX_CONSTANT_GETTER(820B9D58, BoxShape::kEdges)    // BoxShape::EdgeCount

#undef SBX_CONSTANT_GETTER

// BoxShape::Corner
extern "C" REX_FUNC(sub_820B9D38) {
  SBX_COLLISION_FALLBACK(sub_820B9D38)
  ctx.r3.u64 = ctx.r3.u32 + offsetof(BoxShape, corners) + ctx.r4.u32 * sizeof(Vector);
}

// BoxShape::Face
extern "C" REX_FUNC(sub_820B9D48) {
  SBX_COLLISION_FALLBACK(sub_820B9D48)
  ctx.r3.u64 = ctx.r3.u32 + offsetof(BoxShape, faces) + ctx.r4.u32 * sizeof(BoxFace);
}

// Edge corner getters: the edge in r4 (BoxShape) or r3 (BoxEdges).
#define SBX_EDGE_GETTER(address, table, reg)                    \
  extern "C" REX_FUNC(sub_##address) {                          \
    REX_FUNC_PROLOGUE();                                        \
    if (!On()) {                                                \
      __imp__sub_##address(ctx, base);                          \
      return;                                                   \
    }                                                           \
    guest::Guest g(ctx, base);                                  \
    ctx.r3.u64 = *guest::Element<u32_be>(table, ctx.reg.u32);   \
  }

SBX_EDGE_GETTER(820B9DF8, kEdgeStarts, r4)  // BoxShape::EdgeStart
SBX_EDGE_GETTER(820B9E10, kEdgeEnds, r4)    // BoxShape::EdgeEnd
SBX_EDGE_GETTER(820B9E28, kEdgeStarts, r3)  // BoxEdges::Start
SBX_EDGE_GETTER(820B9E40, kEdgeEnds, r3)    // BoxEdges::End

#undef SBX_EDGE_GETTER

// BoxShape::SetCacheWord
extern "C" REX_FUNC(sub_820BA4C8) {
  SBX_COLLISION_FALLBACK(sub_820BA4C8)
  *guest::Element<u32_be>(ctx.r3.u32 + offsetof(BoxShape, cache), ctx.r4.u32) = ctx.r5.u32;
}

// BoxShape::CacheWord
extern "C" REX_FUNC(sub_820BA4D8) {
  SBX_COLLISION_FALLBACK(sub_820BA4D8)
  ctx.r3.u64 = *guest::Element<u32_be>(ctx.r3.u32 + offsetof(BoxShape, cache), ctx.r4.u32);
}

// BoxShape::CopyCache
extern "C" REX_FUNC(sub_820BA8A8) {
  SBX_COLLISION_FALLBACK(sub_820BA8A8)
  BoxShape* to = At<BoxShape>(ctx.r3.u32);
  const BoxShape* from = At<BoxShape>(ctx.r4.u32);
  for (int i = 0; i < 4; i++) {
    to->cache[i] = from->cache[i];
  }
}

// Shape::Radius
extern "C" REX_FUNC(sub_820BA998) {
  SBX_COLLISION_FALLBACK(sub_820BA998)
  ctx.f1.f64 = double(float(At<Shape>(ctx.r3.u32)->radius));
}

// BoxShape::LowerCorner: the axis' corner that's lower in y.
extern "C" REX_FUNC(sub_820BA1C8) {
  SBX_COLLISION_FALLBACK(sub_820BA1C8)
  ctx.r3.u64 = AddressOf(game::BoxLowerCorner(At<BoxShape>(ctx.r3.u32), ctx.r4.u32));
}

// BoxShape::FaceDistance
extern "C" REX_FUNC(sub_820BA210) {
  SBX_COLLISION_FALLBACK(sub_820BA210)
  ctx.f1.f64 = double(game::BoxFaceDistance(g, At<BoxShape>(ctx.r3.u32), ctx.r4.u32,
                                            At<Vector>(ctx.r5.u32)));
}

// BoxShape::Translate
extern "C" REX_FUNC(sub_820BA150) {
  SBX_COLLISION_FALLBACK(sub_820BA150)
  BoxShape* box = At<BoxShape>(ctx.r3.u32);
  const Vector* offset = At<Vector>(ctx.r4.u32);
  for (Vector& corner : box->corners) {
    VectorAddTo(g, &corner, offset);
  }
  for (BoxFace& face : box->faces) {
    const float along = float(Dot(g, &face.direction, offset));
    face.distance = along + face.distance;
  }
  VectorAddTo(g, &box->shape.center, offset);
}

// WordAt8 (linker-shared)
extern "C" REX_FUNC(sub_822B8A90) {
  SBX_COLLISION_FALLBACK(sub_822B8A90)
  ctx.r3.u64 = *At<u32_be>(ctx.r3.u32 + 8);
}

// CollisionShape::CurrentCenter, PreviousCenter
extern "C" REX_FUNC(sub_820BA978) {
  SBX_COLLISION_FALLBACK(sub_820BA978)
  ctx.r3.u64 = At<CollisionShape>(ctx.r3.u32)->current.address + offsetof(Shape, center);
}

extern "C" REX_FUNC(sub_820BA988) {
  SBX_COLLISION_FALLBACK(sub_820BA988)
  ctx.r3.u64 = At<CollisionShape>(ctx.r3.u32)->previous.address + offsetof(Shape, center);
}

// CollisionShape::Type: tail call to slot 4.
extern "C" REX_FUNC(sub_820BAB08) {
  SBX_COLLISION_FALLBACK(sub_820BAB08)
  ShapeType(g, At<CollisionShape>(ctx.r3.u32));
}

// CollisionShape::Previous
extern "C" REX_FUNC(sub_820BAC48) {
  SBX_COLLISION_FALLBACK(sub_820BAC48)
  ctx.r3.u64 = game::CollisionShapePrevious(g, At<CollisionShape>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820BAC88) {
  SBX_COLLISION_FALLBACK(sub_820BAC88)
  ctx.r3.u64 = AddressOf(game::CollisionShapeCurrent(g, At<CollisionShape>(ctx.r3.u32)));
}

// CollisionShape::UpdateBounds
extern "C" REX_FUNC(sub_820BAA50) {
  SBX_COLLISION_FALLBACK(sub_820BAA50)
  game::CollisionShapeUpdateBounds(At<CollisionShape>(ctx.r3.u32));
}

// CollisionShape::~CollisionShape
extern "C" REX_FUNC(sub_820BA8F8) {
  SBX_COLLISION_FALLBACK(sub_820BA8F8)
  game::CollisionShapeDestruct(g, At<CollisionShape>(ctx.r3.u32));
}

// CollisionShape::SetUp
extern "C" REX_FUNC(sub_820BB3C8) {
  SBX_COLLISION_FALLBACK(sub_820BB3C8)
  game::CollisionShapeSetUp(g, At<CollisionShape>(ctx.r3.u32), At<Shape>(ctx.r4.u32),
                            At<Matrix>(ctx.r5.u32), ctx.r6.u32);
}

// CollisionShape::Place
extern "C" REX_FUNC(sub_820BB5A0) {
  SBX_COLLISION_FALLBACK(sub_820BB5A0)
  game::CollisionShapePlace(g, At<CollisionShape>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// CollisionShape::Translate
extern "C" REX_FUNC(sub_820BAB20) {
  SBX_COLLISION_FALLBACK(sub_820BAB20)
  game::CollisionShapeTranslate(g, At<CollisionShape>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Query::SetShapes (linker-shared)
extern "C" REX_FUNC(sub_822DF518) {
  SBX_COLLISION_FALLBACK(sub_822DF518)
  Query* query = At<Query>(ctx.r3.u32);
  query->shape_a.address = ctx.r4.u32;
  query->shape_b.address = ctx.r5.u32;
}

// Contact::Set: f1 depth, f2 time.
extern "C" REX_FUNC(sub_820BC740) {
  SBX_COLLISION_FALLBACK(sub_820BC740)
  SetContact(g, At<QueryContact>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
             ctx.f1.f64, ctx.f2.f64);
}

// Contact::Flip
extern "C" REX_FUNC(sub_820BC690) {
  SBX_COLLISION_FALLBACK(sub_820BC690)
  FlipContact(g, At<QueryContact>(ctx.r3.u32));
}

// BoxBox::SwapForImpact, SwapForPushOut
extern "C" REX_FUNC(sub_820BE2C8) {
  SBX_COLLISION_FALLBACK(sub_820BE2C8)
  SwapForImpact(g, At<Query>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820BEA28) {
  SBX_COLLISION_FALLBACK(sub_820BEA28)
  SwapForPushOut(g, At<Query>(ctx.r3.u32));
}

// BoxBox::FindImpact, FindPushOut (reached through the query's tables)
extern "C" REX_FUNC(sub_820BEE70) {
  SBX_COLLISION_FALLBACK(sub_820BEE70)
  BoxBoxFindImpact(g, At<Query>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820BF960) {
  SBX_COLLISION_FALLBACK(sub_820BF960)
  BoxBoxFindPushOut(g, At<Query>(ctx.r3.u32));
}

// CollisionPair::NextCheckTime
extern "C" REX_FUNC(sub_820BB968) {
  SBX_COLLISION_FALLBACK(sub_820BB968)
  ctx.f1.f64 = double(game::CollisionPairNextCheckTime(g, At<CollisionPair>(ctx.r3.u32)));
}

// CollisionPair::Solve
extern "C" REX_FUNC(sub_820BBC78) {
  SBX_COLLISION_FALLBACK(sub_820BBC78)
  CollisionPair* pair = At<CollisionPair>(ctx.r3.u32);
  ctx.r3.u64 = game::CollisionPairSolve(g, pair) ? 1 : 0;
}

// --- The base shape's virtuals (a sphere about its center) ---

namespace {

constexpr uint32_t kShapeNoCorner = 0x82955D00;  // What Corner and the edges answer.
constexpr uint32_t kShapeNoFace = 0x826B2A80;    // What Face answers.

// Shape::Contains (slot 8): the point within the bounding sphere.
bool ShapeContains(const Shape* shape, const Vector& point, float* dot) {
  Vector offset;
  game::vec::Difference(offset, point, shape->center);
  *dot = game::vec::Dot(offset, offset);
  return *dot < shape->radius * shape->radius;
}

// Shape::Place (slot 9): the source's center through the matrix, and the
// matrix's three rotation rows as the axes (w 0).
void PlaceShape(Shape* shape, const Matrix& matrix, const Shape* source) {
  Vector center;
  game::vec::TransformPoint(center, matrix, source->center);
  shape->center = center;
  const Vector* rows[3] = {&matrix.right, &matrix.up, &matrix.forward};
  for (int i = 0; i < 3; i++) {
    shape->axes[i] = Vector{rows[i]->x, rows[i]->y, rows[i]->z, 0.0f};
  }
}

// Shape::CopyCache (slot 22): both shapes' types asked (not used), then each
// cached word of `from` set on the shape.
void CopyShapeCache(Guest& g, Shape* shape, Shape* from) {
  g.CallVirtual(shape, game::kShapeType);
  g.CallVirtual(from, game::kShapeType);
  const uint32_t count = g.CallVirtual(shape, game::kShapeCacheCount);
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t word = g.CallVirtual(from, game::kShapeTrackPosition, i);
    g.CallVirtual(shape, game::kShapeSetTrackPosition, i, word);
  }
}

}  // namespace

// Shape::Shape: the vtable.
extern "C" REX_FUNC(sub_820B9AA0) {
  SBX_COLLISION_FALLBACK(sub_820B9AA0)
  At<Shape>(ctx.r3.u32)->vtable = kShapeVtable;
}

// Shape::Center: its address.
extern "C" REX_FUNC(sub_820B9648) {
  SBX_COLLISION_FALLBACK(sub_820B9648)
  ctx.r3.u64 = AddressOf(&At<Shape>(ctx.r3.u32)->center);
}

// Shape::SetRadius (slot 1): f1.
extern "C" REX_FUNC(sub_820B9658) {
  SBX_COLLISION_FALLBACK(sub_820B9658)
  At<Shape>(ctx.r3.u32)->radius = float(ctx.f1.f64);
}

// Shape::SetCenter (slot 2): r4 the point.
extern "C" REX_FUNC(sub_820B9650) {
  SBX_COLLISION_FALLBACK(sub_820B9650)
  Shape* shape = At<Shape>(ctx.r3.u32);
  shape->center = *At<Vector>(ctx.r4.u32);
  ctx.r3.u64 = AddressOf(&shape->center);  // As the copy's tail call leaves it.
}

// Shape::MoveCenter (slot 3): its center through the pose at r4.
extern "C" REX_FUNC(sub_820B97F8) {
  SBX_COLLISION_FALLBACK(sub_820B97F8)
  ctx.fpscr.disableFlushMode();
  Shape* shape = At<Shape>(ctx.r3.u32);
  Vector center;
  game::PoseTransformPoint(center, *At<game::ScaledPose>(ctx.r4.u32), shape->center);
  shape->center = center;
  ctx.r3.u64 = AddressOf(&shape->center);  // As the copy leaves it.
}

// Shape::Contains (slot 8): r4 the point.
extern "C" REX_FUNC(sub_820B9488) {
  SBX_COLLISION_FALLBACK(sub_820B9488)
  ctx.fpscr.disableFlushMode();
  float dot = 0.0f;
  ctx.r3.u64 = ShapeContains(At<Shape>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), &dot) ? 1 : 0;
  ctx.f1.f64 = double(dot);  // As the original leaves it.
}

// Shape::Place (slot 9): r4 the matrix, r5 the source shape.
extern "C" REX_FUNC(sub_820B9660) {
  SBX_COLLISION_FALLBACK(sub_820B9660)
  ctx.fpscr.disableFlushMode();
  Shape* shape = At<Shape>(ctx.r3.u32);
  PlaceShape(shape, *At<Matrix>(ctx.r4.u32), At<Shape>(ctx.r5.u32));
  ctx.r3.u64 = AddressOf(&shape->axes[2]);  // As the last copy leaves it.
}

// Shape::Translate (slot 10): r4 the offset.
extern "C" REX_FUNC(sub_820B94E0) {
  SBX_COLLISION_FALLBACK(sub_820B94E0)
  ctx.fpscr.disableFlushMode();
  Shape* shape = At<Shape>(ctx.r3.u32);
  game::vec::AddTo(shape->center, *At<Vector>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(&shape->center);  // As the tail call leaves it.
}

// Shape::Corner and the edges' corners (slots 12, 16, 18), Shape::Face
// (slot 14): a shape without them answers fixed addresses.
extern "C" REX_FUNC(sub_820B97D8) {
  SBX_COLLISION_FALLBACK(sub_820B97D8)
  ctx.r3.u64 = kShapeNoCorner;
}

extern "C" REX_FUNC(sub_820B97E8) {
  SBX_COLLISION_FALLBACK(sub_820B97E8)
  ctx.r3.u64 = kShapeNoFace;
}

// Shape::CopyCache (slot 22): r4 the shape the cache comes from.
extern "C" REX_FUNC(sub_820B9738) {
  SBX_COLLISION_FALLBACK(sub_820B9738)
  CopyShapeCache(g, At<Shape>(ctx.r3.u32), At<Shape>(ctx.r4.u32));
}

// --- Spheres, the other shapes' tests and the flat ground ---

// Shape::SegmentHits (slot 7): r4 the hit, r5 and r6 the segment's ends.
extern "C" REX_FUNC(sub_820B9508) {
  SBX_COLLISION_FALLBACK(sub_820B9508)
  Scalar(g);
  ctx.r3.u64 = SphereSegmentHits(At<Shape>(ctx.r3.u32), At<SegmentHit>(ctx.r4.u32),
                                 At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32)) ? 1 : 0;
}

// BoxShape::SegmentHits (slot 7)
extern "C" REX_FUNC(sub_820B9E58) {
  SBX_COLLISION_FALLBACK(sub_820B9E58)
  Scalar(g);
  ctx.r3.u64 = BoxSegmentHits(At<BoxShape>(ctx.r3.u32), At<SegmentHit>(ctx.r4.u32),
                              At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32)) ? 1 : 0;
}

// BoxShape::Contains (slot 8): r4 the point.
extern "C" REX_FUNC(sub_820BA030) {
  SBX_COLLISION_FALLBACK(sub_820BA030)
  Scalar(g);
  ctx.r3.u64 = BoxContains(At<BoxShape>(ctx.r3.u32), At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// BoxShape::Bounds: r4 the low corner, r5 the high one.
extern "C" REX_FUNC(sub_820BA088) {
  SBX_COLLISION_FALLBACK(sub_820BA088)
  Scalar(g);
  BoxBounds(At<BoxShape>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// BoxShape::SetHalfExtents: r4 the extents.
extern "C" REX_FUNC(sub_820BA4E8) {
  SBX_COLLISION_FALLBACK(sub_820BA4E8)
  Scalar(g);
  BoxSetHalfExtents(At<BoxShape>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// BoxShape::SetCenter (slot 2): r4 the center.
extern "C" REX_FUNC(sub_820BA6E8) {
  SBX_COLLISION_FALLBACK(sub_820BA6E8)
  Scalar(g);
  BoxSetCenter(At<BoxShape>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// BoxShape::SetScaledFrom (slot 6): r4 the other box, f1 the scale.
extern "C" REX_FUNC(sub_820BB0B8) {
  SBX_COLLISION_FALLBACK(sub_820BB0B8)
  Scalar(g);
  BoxSetScaledFrom(g, At<BoxShape>(ctx.r3.u32), At<BoxShape>(ctx.r4.u32), ctx.f1.f64);
}

// BoxShape::SetSize (slot 1): f1 the half size.
extern "C" REX_FUNC(sub_820BB258) {
  SBX_COLLISION_FALLBACK(sub_820BB258)
  Scalar(g);
  BoxSetSize(At<BoxShape>(ctx.r3.u32), float(ctx.f1.f64));
}

// BoxShape::MoveCenter (slot 3): r4 the pose.
extern "C" REX_FUNC(sub_820BB298) {
  SBX_COLLISION_FALLBACK(sub_820BB298)
  BoxMoveCenter(g, At<BoxShape>(ctx.r3.u32), At<game::ScaledPose>(ctx.r4.u32));
}

// FlatGround::Ground: r3 the ground, r4 the result, r5 the point, r6 the
// point's route position (not read).
extern "C" REX_FUNC(sub_820BBFE0) {
  SBX_COLLISION_FALLBACK(sub_820BBFE0)
  ctx.r3.u64 = FlatGroundProbe(At<game::GroundResult>(ctx.r4.u32), At<Vector>(ctx.r5.u32)) ? 1 : 0;
}

// FlatGround::GroundWithoutKind: r3 the result, r4 the point, r5 its route position.
extern "C" REX_FUNC(sub_820BC318) {
  SBX_COLLISION_FALLBACK(sub_820BC318)
  ctx.r3.u64 = FlatGroundProbeBare(At<game::GroundResult>(ctx.r3.u32), At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// FlatGround::PushOut: r3 the ground, r4 the hit, r5 the shape.
extern "C" REX_FUNC(sub_820BC3A8) {
  SBX_COLLISION_FALLBACK(sub_820BC3A8)
  ctx.r3.u64 = FlatGroundPushOut(g, At<game::CollisionHit>(ctx.r4.u32), At<Shape>(ctx.r5.u32)) ? 1 : 0;
}

// FlatGround::PushOutShape: r3 the hit, r4 the shape (the world's flat ground).
extern "C" REX_FUNC(sub_820BC670) {
  SBX_COLLISION_FALLBACK(sub_820BC670)
  ctx.r3.u64 = FlatGroundPushOut(g, At<game::CollisionHit>(ctx.r3.u32), At<Shape>(ctx.r4.u32)) ? 1 : 0;
}

// Contact::SetWithPush: r4 the position, r5 the normal, r6 the push, f1 the
// depth, f2 the time.
extern "C" REX_FUNC(sub_820BC6E0) {
  SBX_COLLISION_FALLBACK(sub_820BC6E0)
  SetContactWithPush(At<QueryContact>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                     At<Vector>(ctx.r6.u32), float(ctx.f1.f64), float(ctx.f2.f64));
}

// Query::SpheresSeparatedAfterMove
extern "C" REX_FUNC(sub_820BCD60) {
  SBX_COLLISION_FALLBACK(sub_820BCD60)
  ctx.r3.u64 = SpheresSeparatedAfterMove(g, At<Query>(ctx.r3.u32)) ? 1 : 0;
}

// Query::SpheresImpact, SpheresPushOut (the tables' sphere and sphere)
extern "C" REX_FUNC(sub_820BD578) {
  SBX_COLLISION_FALLBACK(sub_820BD578)
  SpheresImpact(g, At<Query>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820BD730) {
  SBX_COLLISION_FALLBACK(sub_820BD730)
  SpheresPushOut(g, At<Query>(ctx.r3.u32));
}

// Query::EdgesPushOut, CornersPushOut
extern "C" REX_FUNC(sub_820BD880) {
  SBX_COLLISION_FALLBACK(sub_820BD880)
  EdgesPushOut(g, At<Query>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820BDC78) {
  SBX_COLLISION_FALLBACK(sub_820BDC78)
  CornersPushOut(g, At<Query>(ctx.r3.u32));
}

// BoxBox::PushOutAlong: r3 the smallest push, r4 its face, f1 the direction
// along the axis, f2 the position on it, r7 and r8 the axis' faces.
extern "C" REX_FUNC(sub_820BDF10) {
  SBX_COLLISION_FALLBACK(sub_820BDF10)
  Scalar(g);
  PushOutAlong(At<f32_be>(ctx.r3.u32), At<guest::i32_be>(ctx.r4.u32), float(ctx.f1.f64),
               float(ctx.f2.f64), ctx.r7.s32, ctx.r8.s32);
}

// Query::CornersFacesImpact: A's corners against B's faces.
extern "C" REX_FUNC(sub_820BE328) {
  SBX_COLLISION_FALLBACK(sub_820BE328)
  CornersFacesImpact(g, At<Query>(ctx.r3.u32));
}

// The impact tables' shapes with corners: each against the other's faces.
extern "C" REX_FUNC(sub_820BE698) {
  SBX_COLLISION_FALLBACK(sub_820BE698)
  guest::StackFrame frame(ctx, 96);  // The original's, so the tests' frames sit where they did.
  Query* query = At<Query>(ctx.r3.u32);
  CornersFacesImpact(g, query);
  SwapForImpact(g, query);
  CornersFacesImpact(g, query);
  SwapForImpact(g, query);
}

// Query::SphereFacesImpact: sphere A against B's faces.
extern "C" REX_FUNC(sub_820BE6E0) {
  SBX_COLLISION_FALLBACK(sub_820BE6E0)
  SphereFacesImpact(g, At<Query>(ctx.r3.u32));
}

// The impact tables' faces and sphere: B the sphere.
extern "C" REX_FUNC(sub_820BE9E8) {
  SBX_COLLISION_FALLBACK(sub_820BE9E8)
  guest::StackFrame frame(ctx, 96);  // The original's, so the tests' frames sit where they did.
  Query* query = At<Query>(ctx.r3.u32);
  SwapForImpact(g, query);
  SphereFacesImpact(g, query);
  SwapForImpact(g, query);
}

// The push-out tables' shapes with corners: corners both ways, then edges.
extern "C" REX_FUNC(sub_820BEA88) {
  SBX_COLLISION_FALLBACK(sub_820BEA88)
  guest::StackFrame frame(ctx, 96);  // The original's, so the tests' frames sit where they did.
  Query* query = At<Query>(ctx.r3.u32);
  CornersPushOut(g, query);
  SwapForPushOut(g, query);
  CornersPushOut(g, query);
  SwapForPushOut(g, query);
  EdgesPushOut(g, query);
}

// Query::SphereBoxPushOut: r4 1 when the sphere is B.
extern "C" REX_FUNC(sub_820BF4C8) {
  SBX_COLLISION_FALLBACK(sub_820BF4C8)
  SphereBoxPushOut(g, At<Query>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// The push-out tables' sphere and box, box and sphere.
extern "C" REX_FUNC(sub_820BF9E0) {
  SBX_COLLISION_FALLBACK(sub_820BF9E0)
  SphereBoxPushOut(g, At<Query>(ctx.r3.u32), false);
}

extern "C" REX_FUNC(sub_820BF9E8) {
  SBX_COLLISION_FALLBACK(sub_820BF9E8)
  SphereBoxPushOut(g, At<Query>(ctx.r3.u32), true);
}
