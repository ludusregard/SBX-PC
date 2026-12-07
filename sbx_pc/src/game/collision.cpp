// Native collision shapes and pair solver (--native_collision): shapes and
// shape records, the box-box test, and the pair response.
//
// Still recompiled: matrix math, memcpy, operator new/delete, and the car
// physics calls the response makes (CollisionObject::Translate,
// AccumulateForce, AddContact, RigidBody::ContactImpulseWith). Every float
// step keeps the original's order and fused rounding so replays match.

#include "game/collision.h"
#include "base/settings.h"
#include "game/math.h"
#include "game/physics.h"

#include <cfloat>
#include <cmath>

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
using game::Shape;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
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

// Nonzero while the recompiled solver runs (a fixed body meeting an impulse):
// overrides it reaches run the recompiled functions too, so its stack stays
// the game's.
thread_local int recompiled_solves = 0;

bool On() { return recompiled_solves == 0 && SBX_GET(native_collision); }

}  // namespace

bool game::InRecompiledSolve() { return recompiled_solves != 0; }

namespace {

// Flush-to-zero off for scalar float steps, as the original sets it.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// fmadds/fmsubs: rounded once from the double result.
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

// Guest stack space for temporaries passed by address to recompiled code.
template <typename T>
class GuestTemporaries {
 public:
  explicit GuestTemporaries(Guest& g)
      : frame_(g.ctx, (80 + uint32_t(sizeof(T)) + 15) & ~15u), locals_(At<T>(frame_.Local(80))) {}
  T* operator->() const { return locals_; }
  T* get() const { return locals_; }

 private:
  guest::StackFrame frame_;
  T* locals_;
};

// --- Vector library and recompiled helpers

void VectorCopy(Guest& g, Vector* to, const Vector* from) { g.Call(sub_82291B20, to, from); }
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
void SetIdentity(Guest& g, Matrix* matrix) { g.Call(sub_82291120, matrix); }
void Memcpy(Guest& g, void* to, const void* from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);
}

// Rigid body accessors (vehicle_accessors.cpp).
float Mass(Guest& g, RigidBody* body) {
  g.Call(sub_825741C0, body);
  Scalar(g);
  return float(g.ctx.f1.f64);
}
bool IsFixed(Guest& g, RigidBody* body) { return (g.Call(sub_820B64D0, body) & 0xFF) != 0; }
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
  GuestTemporaries<Temporaries> t(g);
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
  GuestTemporaries<Temporaries> t(g);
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
  GuestTemporaries<Temporaries> t(g);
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
  GuestTemporaries<Temporaries> t(g);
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

// Query::Separated, Query::SeparatedAfterMove: non-box shapes (none in the
// game) go to the recompiled test.
uint32_t QuerySeparated(Guest& g, Query* query, u32_be* cache) {
  if (ShapeType(g, query->shape_a) == game::kBoxType &&
      ShapeType(g, query->shape_b) == game::kBoxType) {
    return BoxBoxSeparated(g, query, cache);
  }
  return g.Call(sub_820BCD60, query);
}

uint32_t QuerySeparatedAfterMove(Guest& g, Query* query) {
  if (ShapeType(g, query->shape_a) == game::kBoxType &&
      ShapeType(g, query->shape_b) == game::kBoxType) {
    return BoxBoxSeparatedAfterMove(g, query);
  }
  return g.Call(sub_820BCD60, query);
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
  GuestTemporaries<Temporaries> t(g);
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
    // Recompiled: never ran in play.
    for (uint32_t axis = 0; axis < 3; axis++) {
      g.ctx.f1.f64 = double(float(Axis(t->along, axis)));
      g.ctx.f2.f64 = double(float(Axis(corner.point, axis)));
      g.Call(sub_820BDF10, &t->way_out, &t->face, 0u, 0u, axis, axis + 3);
    }
    Scalar(g);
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
  // Contact::Set's other form, recompiled: never ran in play.
  g.ctx.f1.f64 = double(depth);
  g.ctx.f2.f64 = 0.0;
  g.Call(sub_820BC6E0, &query->contact, point, &face->direction, &query->direction);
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
  GuestTemporaries<Temporaries> t(g);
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
  query->contact.unknown_56 = 2.0f;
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

void PushOut(Guest& g, CollisionObject* object, const QueryContact* contact, float depth,
             float share) {
  struct Temporaries {
    Vector push, offset;
  };
  GuestTemporaries<Temporaries> t(g);
  Scaled(g, &t->push, &contact->push_direction, depth);
  Scaled(g, &t->offset, &t->push, share);
  g.Call(sub_820B7A00, object, &t->offset);  // CollisionObject::Translate
  Scalar(g);
}

// CollisionPair::Respond: push-out shares are the other's mass over both; a
// fixed body isn't moved and the other takes it all.
void Respond(Guest& g, CollisionObject* a, CollisionObject* b, const QueryContact* contact) {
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
        PushOut(g, a, contact, depth, share_a);
      }
    }
    if (push_b) {
      PushOut(g, b, contact, depth, share_b);
    }
  }

  struct Temporaries {
    Vector force, scaled;
  };
  GuestTemporaries<Temporaries> t(g);
  const bool impulse_a = (a->response_groups & b->groups) != 0;
  const bool impulse_b = (b->response_groups & a->groups) != 0;
  float impulse = 0.0f;
  if (impulse_a || impulse_b) {
    // RigidBody::ContactImpulseWith
    g.Call(sub_820B7168, a->body.get(), &contact->position, &contact->normal, b->body.get());
    Scalar(g);
    impulse = float(g.ctx.f1.f64);
    const float scale = *At<f32_be>(kImpulseScale);
    Scaled(g, &t->scaled, &contact->normal, scale * impulse);
    VectorCopy(g, &t->force, &t->scaled);
    if (impulse_a) {
      g.Call(sub_820B7C90, a, &contact->position, &t->force);  // CollisionObject::AccumulateForce
    }
    if (impulse_b) {
      Scaled(g, &t->scaled, &t->force, -1.0);
      g.Call(sub_820B7C90, b, &contact->position, &t->scaled);
    }
  }

  // CollisionObject::AddContact: null when the pool is used up.
  if (Contact* added = At<Contact>(g.Call(sub_820B7AF0, a))) {
    VectorCopy(g, &added->direction, &contact->normal);
    VectorCopy(g, &added->point, &contact->position);
    added->strength = impulse;
    added->other = b;
    added->other_groups = b->groups;
  }
  if (Contact* added = At<Contact>(g.Call(sub_820B7AF0, b))) {
    Scaled(g, &t->scaled, &contact->normal, -1.0);
    VectorCopy(g, &added->direction, &t->scaled);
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
// (1, 0, 0) when too short.
void PushOutDirection(Guest& g, CollisionObject* a, CollisionObject* b, Vector* direction) {
  struct Temporaries {
    Vector between, unit_x;
  };
  GuestTemporaries<Temporaries> t(g);
  const Vector* previous_b = &b->shape.previous->center;
  const Vector* previous_a = &a->shape.previous->center;
  Difference(g, &t->between, previous_a, previous_b);
  VectorCopy(g, direction, &t->between);
  Scalar(g);
  for (uint32_t axis = 0; axis < 3; axis++) {
    const float sizes = Axis(a->size, axis) * Axis(b->size, axis);
    SetAxis(*direction, axis, sizes * Axis(*direction, axis));
  }
  if (LengthSquared(g, direction) < kContactSlop) {
    t->unit_x = Vector{1.0f, 0.0f, 0.0f, 0.0f};
    VectorCopy(g, direction, &t->unit_x);
  }
  Normalize(g, direction);
}

// RigidBody::ContactImpulseWith reads stack leftovers for a fixed body (the
// half of the sum it never wrote), which only the full recompiled solver
// leaves as the game does. The game's cars aren't fixed.
bool ImpulseMeetsFixedBody(const CollisionPair* pair) {
  const CollisionObject* a = pair->a;
  const CollisionObject* b = pair->b;
  const bool impulse = (a->response_groups & b->groups) != 0 ||
                       (b->response_groups & a->groups) != 0;
  return impulse && (a->body->fixed != 0 || b->body->fixed != 0);
}

}  // namespace

// --- Exported to other native code (game/collision.h)

// BoxShape::SetCorners: from its low and high corners, in its own space.
void game::BoxSetCorners(Guest& g, BoxShape* box, const Vector* low, const Vector* high) {
  struct Temporaries {
    Vector sum, half, axis;
  };
  GuestTemporaries<Temporaries> t(g);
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
  GuestTemporaries<Temporaries> t(g);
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
    GuestTemporaries<BoxShape> lowered(g);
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
  GuestTemporaries<Vector> between(g);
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
  struct Temporaries {
    Query query;
    Vector direction;
  };
  GuestTemporaries<Temporaries> t(g);
  Query* query = &t->query;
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
  PushOutDirection(g, pair->a, pair->b, &t->direction);
  for (int i = 0; i < 3 && QueryFindPushOut(g, query, &t->direction); i++) {
    Respond(g, pair->a, pair->b, &query->contact);
    touched = true;
    if (!PushesBothWays(pair->a, pair->b) || QuerySeparatedAfterMove(g, query)) {
      return true;
    }
  }
  return touched;
}

// --- Overrides

#define SBX_COLLISION_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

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
  const uint32_t box = ctx.r3.u32;
  const uint32_t first = *guest::Element<u32_be>(kAxisCorners, ctx.r4.u32);
  const uint32_t second = first ^ 2;
  const uint32_t corners = box + offsetof(BoxShape, corners);
  const float a = guest::Element<Vector>(corners, first)->y;
  const float b = guest::Element<Vector>(corners, second)->y;
  ctx.r3.u64 = corners + (a < b ? first : second) * sizeof(Vector);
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

// CollisionShape::Previous, Current
extern "C" REX_FUNC(sub_820BAC48) {
  SBX_COLLISION_FALLBACK(sub_820BAC48)
  CollisionShape* record = At<CollisionShape>(ctx.r3.u32);
  ShapeType(g, record);
  ctx.r3.u64 = record->previous.address;
}

extern "C" REX_FUNC(sub_820BAC88) {
  SBX_COLLISION_FALLBACK(sub_820BAC88)
  CollisionShape* record = At<CollisionShape>(ctx.r3.u32);
  ShapeType(g, record);
  ctx.r3.u64 = record->current.address;
}

// CollisionShape::UpdateBounds
extern "C" REX_FUNC(sub_820BAA50) {
  SBX_COLLISION_FALLBACK(sub_820BAA50)
  game::CollisionShapeUpdateBounds(At<CollisionShape>(ctx.r3.u32));
}

// CollisionShape::~CollisionShape
extern "C" REX_FUNC(sub_820BA8F8) {
  SBX_COLLISION_FALLBACK(sub_820BA8F8)
  CollisionShape* record = At<CollisionShape>(ctx.r3.u32);
  for (guest::ptr<Shape>* placement : {&record->previous, &record->current}) {
    if (Shape* object = *placement) {
      g.CallVirtual(object, game::kShapeDelete, 1u);
      *placement = nullptr;
    }
  }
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
  if (ImpulseMeetsFixedBody(pair)) {
    recompiled_solves++;
    __imp__sub_820BBC78(ctx, base);
    recompiled_solves--;
    return;
  }
  ctx.r3.u64 = game::CollisionPairSolve(g, pair) ? 1 : 0;
}
