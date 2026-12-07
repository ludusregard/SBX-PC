// Native collision world (--native_car_physics; game/physics.h): set-up and
// teardown, objects, pairs, and each tick's update (pairs solved, objects
// collided with the track's wall and ground queries, responses with surface
// friction and bounce).
//
// Accessors, pow, memcpy and operator new/delete go through their overrides
// or stay recompiled; game/collision.h and game/rigid_body.cpp are called
// directly. Every float step keeps the original's order so replays match.

#include "base/settings.h"
#include "game/collision.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/track_collision.h"

#include <cmath>

SBX_SETTING_DECLARE(bool, native_car_physics);

namespace {

using game::CollisionHit;
using game::CollisionObject;
using game::CollisionPair;
using game::CollisionWorld;
using game::Contact;
using game::Matrix;
using game::RigidBody;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::ptr;
using guest::u32_be;

// Off while CollisionPair::Solve runs the recompiled solver (InRecompiledSolve),
// so the stack the original reads stays the game's.
bool On() { return !game::InRecompiledSolve() && SBX_GET(native_car_physics); }

// Writable globals.
constexpr uint32_t kWorld = 0x826B2A68;       // CollisionWorld*.
constexpr uint32_t kWallQuery = 0x826B2A58;   // Queries Collide calls.
constexpr uint32_t kGroundQuery = 0x826B2A5C;
constexpr uint32_t kClock = 0x826B2A60;       // The pairs' clock.
constexpr uint32_t kStep = 0x826B2A64;        // Its last step.

// Query and ground callback code addresses: Create's defaults, then Setup's.
constexpr uint32_t kNoQuery = 0x82433058;             // No hits.
constexpr uint32_t kDefaultGroundQuery = 0x820BC670;
constexpr uint32_t kDefaultCallback = 0x820BC318;
constexpr uint32_t kTrackWallHits = 0x820FF300;       // TrackCollision::WallHits
constexpr uint32_t kTrackGroundHits = 0x820FED20;     // TrackCollision::GroundHits
constexpr uint32_t kTrackCallback = 0x820FEC00;

// Setup's world sizes.
constexpr uint32_t kObjects = 50;
constexpr uint32_t kPairs = 1000;
constexpr uint32_t kContacts = 100;
constexpr uint32_t kQueryHits = 32;

constexpr float kWorldStep = 0.033333335f;  // 1/30 s.
constexpr float kClockWrap = 3600.0f;       // The pairs' clock wraps back by this.
constexpr float kSpinSpeed = 4.0f;          // Below it, a spinning car on the ground...
constexpr float kSpinAlong = 0.5f;          // ...hitting the ground this square on skips it.
constexpr float kBounceBase = 0.1f;         // Bounce = (surface C + this) / 2.
constexpr double kFrictionFalloff = double(0.85f);  // pow(this, speed) scales the rolling push.
constexpr float kWallFrictionGround = 0.25f;  // Setup's surface A for 0x04000000.

// Surface bits.
constexpr uint32_t kSurfaceKinds = 0x07000000;
constexpr uint32_t kSurfaceWall = 0x01000000;
constexpr uint32_t kSurfaceSubtractsFriction = 0x02000000;
constexpr uint32_t kSurfaceNoRolling = 0x04000000;
constexpr uint32_t kContactSurfaceBits = 0x80FFFFFF;  // What a track contact keeps at +0.

constexpr uint32_t kNoKey = 0xFFFFFFFF;  // Merged hit key.

// operator new[] stores the count this far before the array.
constexpr uint32_t kArrayCount = 16;

// Flush-to-zero off for scalar float steps.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// Guest stack temporaries from +80 of a frame of the original's size.
template <typename T, uint32_t kFrameSize>
class GuestFrame {
  static_assert(80 + sizeof(T) <= kFrameSize);

 public:
  explicit GuestFrame(Guest& g) : frame_(g.ctx, kFrameSize), locals_(At<T>(frame_.Local(80))) {}
  T* operator->() const { return locals_; }
  T* get() const { return locals_; }

 private:
  guest::StackFrame frame_;
  T* locals_;
};

// Read from the global each time, as the original does.
CollisionWorld* World() { return *At<ptr<CollisionWorld>>(kWorld); }
f32_be& Clock() { return *At<f32_be>(kClock); }
f32_be& LastStep() { return *At<f32_be>(kStep); }

// --- Vector library and recompiled helpers

const Vector* Copy(Guest& g, Vector* to, const Vector* from) {
  const Vector* result = At<Vector>(g.Call(sub_82291B20, to, from));
  Scalar(g);
  return result;
}
void CopyZero(Guest& g, Vector* to) { Copy(g, to, At<Vector>(game::kZeroVector)); }
void Add(Guest& g, Vector* v, const Vector* offset) {
  Scalar(g);
  game::vec::AddTo(*v, *offset);
}
void Subtract(Guest& g, Vector* v, const Vector* offset) {
  Scalar(g);
  game::vec::SubFrom(*v, *offset);
}
void ScaleBy(Guest& g, Vector* v, double by) {
  Scalar(g);
  game::vec::ScaleBy(*v, by);
}
void DivideBy(Guest& g, Vector* v, double by) {
  Scalar(g);
  game::vec::DivideBy(*v, by);
}
const Vector* Scaled(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::Scaled(*out, *v, by);
  return out;
}
const Vector* Sum(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Sum(*out, *a, *b);
  return out;
}
const Vector* Difference(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Difference(*out, *a, *b);
  return out;
}
const Vector* Cross(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Cross(*out, *a, *b);
  return out;
}
double Dot(Guest& g, const Vector* a, const Vector* b) {
  Scalar(g);
  return double(game::vec::Dot(*a, *b));
}
double LengthSquared(Guest& g, const Vector* v) {
  Scalar(g);
  return double(game::vec::Dot(*v, *v));
}
void Normalize(Guest& g, Vector* v) {
  Scalar(g);
  game::vec::NormalizeSelf(*v);
}
double Sqrt(Guest& g, double v) {
  Scalar(g);
  return double(game::vec::Sqrt(v));  // sqrtf
}
double Pow(Guest& g, double x, double y) {
  g.ctx.f1.f64 = x;
  g.ctx.f2.f64 = y;
  g.Call(sub_8258E778);  // pow
  Scalar(g);
  return g.ctx.f1.f64;
}

uint32_t New(Guest& g, uint32_t size) { return g.Call(sub_8258C000, size); }
uint32_t NewArray(Guest& g, uint32_t size) { return g.Call(sub_8258C0C0, size); }
void Delete(Guest& g, uint32_t block) { g.Call(sub_8258C868, block); }
void DeleteArray(Guest& g, uint32_t block) { g.Call(sub_8258C940, block); }
void Memcpy(Guest& g, void* to, const void* from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);
}

// Vehicle accessors.
const Matrix* BodyMatrix(Guest& g, RigidBody* body) {
  return At<Matrix>(g.Call(sub_820B67D0, body));  // RigidBody::Matrix
}
Vector* CenterOfMass(Guest& g, RigidBody* body) {
  return At<Vector>(g.Call(sub_820B65A0, body));  // Contact::Position on the body
}
const Vector* VelocityDirection(Guest& g, RigidBody* body) {
  return At<Vector>(g.Call(sub_820B6720, body));  // RigidBody::Field144
}
float Speed(Guest& g, RigidBody* body) {
  const float speed = At<Vector>(g.Call(sub_820B6728, body))->x;  // RigidBody::Field160
  Scalar(g);
  return speed;
}
void AddForce(Guest& g, RigidBody* body, const Vector* force) {
  g.Call(sub_820B67F8, body, force);
  Scalar(g);
}
void AddTorque(Guest& g, RigidBody* body, const Vector* torque) {
  g.Call(sub_820B6800, body, torque);
  Scalar(g);
}
void AddTorqueAt(Guest& g, RigidBody* body, const Vector* force, const Vector* point) {
  g.Call(sub_820B6878, body, force, point);
  Scalar(g);
}
void SetCenterOfMassPosition(Guest& g, RigidBody* body, const Vector* position) {
  g.Call(sub_820B7050, body, position);
  Scalar(g);
}
float ShapeFriction(Guest& g, game::Shape* shape) {
  g.Call(sub_820B94F0, shape);  // Object344::Float28
  Scalar(g);
  return float(g.ctx.f1.f64);
}
void Link(Guest& g, CollisionObject* object, ptr<CollisionObject>* list) {
  g.Call(sub_820B7A90, object, list);
}
void Unlink(Guest& g, CollisionObject* object, ptr<CollisionObject>* list) {
  g.Call(sub_820B7AB8, object, list);
}
uint32_t PairListHead(Guest& g, CollisionObject* object) {
  return g.Call(sub_820B7B58, object);  // CollisionObject::Word264
}
void SetPairListHead(Guest& g, CollisionObject* object, CollisionPair* pair) {
  g.Call(sub_820B7B60, object, pair);  // CollisionObject::SetWord264
}
Contact* NewContact(Guest& g) { return At<Contact>(g.Call(sub_820B88E0)); }
CollisionHit* QueryHits(Guest& g) { return At<CollisionHit>(g.Call(sub_820B8B38)); }
CollisionHit* MergedHits(Guest& g) { return At<CollisionHit>(g.Call(sub_820B8B48)); }
void CopyHit(Guest& g, CollisionHit* to, const CollisionHit* from) {
  g.Call(sub_820B7C10, to, from);  // CollisionRecord::Copy
}
game::Shape* CurrentShape(Guest& g, game::CollisionShape* record) {
  return At<game::Shape>(g.Call(sub_822B8A90, record));  // CollisionShape::Current
}

// Collision surface values by surface bits.
float SurfaceValue(Guest& g, Guest::Function* getter, uint32_t surface) {
  g.Call(getter, surface);
  Scalar(g);
  return float(g.ctx.f1.f64);
}
void SetSurfaceValue(Guest& g, Guest::Function* setter, uint32_t surface, float value) {
  g.ctx.f1.f64 = value;
  g.Call(setter, 0u, surface);
  Scalar(g);
}

float AsFloat(int64_t count) { return float(double(count)); }

}  // namespace

// --- Collision objects

// CollisionObject::ResetTransform: both placements at the body's matrix.
void game::CollisionObjectResetTransform(Guest& g, CollisionObject* object) {
  object->moved = 1;
  CollisionShapePlace(g, &object->shape, BodyMatrix(g, object->body));
  CollisionShapePlace(g, &object->shape, BodyMatrix(g, object->body));
}

// CollisionObject::Init: collides with every group by default.
void game::CollisionObjectInit(Guest& g, CollisionObject* object, RigidBody* body, Shape* shape,
                               uint32_t groups, uint32_t memory) {
  object->body = body;
  object->template_shape = shape;
  object->groups = groups;
  CollisionShapeSetUp(g, &object->shape, shape, BodyMatrix(g, body), memory);
  object->collides_with = 0xFFFFFFFF;
  object->unknown_252 = 0xFFFFFFFF;
  object->response_groups = 0xFFFFFFFF;
  object->push_out_groups = 0xFFFFFFFF;
  CopyZero(g, &object->unknown_160[0]);
  CopyZero(g, &object->unknown_160[1]);
  object->push_count = 0;
  object->contacts = 0;
  object->unknown_236 = 0;
  object->size.x = 1.0f;
  object->size.y = 1.0f;
  object->size.z = 1.0f;
  object->unknown_268 = 0;
  object->torque_scale = 1.0f;
  object->unknown_272 = 0;
  object->unknown_276 = 0;
  object->friction_from_shape = 0;
  object->keep_placement = 0;
  object->moved = 0;
  object->unknown_264 = 0;
  CopyZero(g, &object->unknown_304);
}

// CollisionObject::Translate
void game::CollisionObjectTranslate(Guest& g, CollisionObject* object, const Vector* offset) {
  struct Locals {
    Vector center;
  };
  GuestFrame<Locals, 128> t(g);
  t->center = *CenterOfMass(g, object->body);
  Add(g, &t->center, offset);
  SetCenterOfMassPosition(g, object->body, &t->center);
  CollisionShapeTranslate(g, &object->shape, offset);
  Add(g, &object->unknown_304, offset);
  object->keep_placement = 0;
}

// CollisionObject::AddContact: nullptr when the pool is used up.
Contact* game::CollisionObjectAddContact(Guest& g, CollisionObject* object) {
  Contact* contact = NewContact(g);
  if (contact != nullptr) {
    contact->next.address = object->contacts;
    object->contacts = AddressOf(contact);
  }
  return contact;
}

// CollisionObject::AccumulateForce: torque is summed, but per axis only the
// largest force is kept. The world's update applies them.
void game::CollisionObjectAccumulateForce(Guest& g, CollisionObject* object, const Vector* point,
                                          const Vector* force) {
  struct Locals {
    Vector torque;  // +80
    Vector arm;     // +96
    Vector crossed; // +112
  };
  GuestFrame<Locals, 160> t(g);
  Scalar(g);
  t->torque.w = 0.0f;
  const Vector* arm = Difference(g, &t->arm, point, CenterOfMass(g, object->body));
  Copy(g, &t->torque, Cross(g, &t->crossed, arm, force));
  Add(g, &object->unknown_160[1], &t->torque);
  Vector& largest = object->unknown_160[0];
  if (std::fabs(float(force->x)) > std::fabs(float(largest.x))) {
    largest.x = force->x;
  }
  if (std::fabs(float(force->y)) > std::fabs(float(largest.y))) {
    largest.y = force->y;
  }
  if (std::fabs(float(force->z)) > std::fabs(float(largest.z))) {
    largest.z = force->z;
  }
  object->keep_placement = 0;
  object->push_count = object->push_count + 1;
}

// --- Track hits

namespace {

// CollisionRecords::Merge's temporaries.
struct MergeLocals {
  uint8_t unknown_80[16];
  Vector scaled;     // +96
  Vector hit_push;   // +112
  Vector into_push;  // +128
  Vector sum;        // +144
};

// Sums push x depth; the first merge also converts `into` itself.
void MergePush(Guest& g, MergeLocals* t, CollisionHit* into, const CollisionHit* hit,
               bool first) {
  if (!first) {
    Add(g, &into->push, Scaled(g, &t->scaled, &hit->push, hit->depth));
    return;
  }
  const Vector* hit_push = Scaled(g, &t->hit_push, &hit->push, hit->depth);
  const Vector* into_push = Scaled(g, &t->into_push, &into->push, into->depth);
  Copy(g, &into->push, Sum(g, &t->sum, into_push, hit_push));
}

void PushToDirectionAndDepth(Guest& g, CollisionHit* hit) {
  const double length_squared = LengthSquared(g, &hit->push);
  if (length_squared == 0.0) {
    hit->depth = 0.0f;
    return;
  }
  const double length = Sqrt(g, length_squared);
  hit->depth = float(length);
  DivideBy(g, &hit->push, length);
}

}  // namespace

// CollisionRecords::Merge: same-key hits averaged into one; `summary`
// averages the merged hits that have a surface kind. Returns the merged count.
uint32_t game::CollisionRecordsMerge(Guest& g, CollisionHit* out, CollisionHit* summary,
                                     const CollisionHit* hits, uint32_t count) {
  GuestFrame<MergeLocals, 304> t(g);
  for (uint32_t i = 0; i < count; i++) {
    CopyHit(g, &out[i], &hits[i]);
  }
  int32_t kept = 0;
  for (uint32_t i = 0; i < count; i++) {
    CollisionHit* hit = &out[i];
    if (hit->key == kNoKey) {
      continue;
    }
    int32_t merged = 0;
    for (uint32_t j = i + 1; j < count; j++) {
      CollisionHit* other = &out[j];
      if (hit->key != other->key) {
        continue;
      }
      Add(g, &hit->point, &other->point);
      Add(g, &hit->normal, &other->normal);
      MergePush(g, t.get(), hit, other, merged <= 0);
      other->key = kNoKey;
      merged++;
    }
    if (merged != 0) {
      const float average = 1.0f / AsFloat(merged + 1);
      ScaleBy(g, &hit->point, average);
      ScaleBy(g, &hit->normal, average);
      ScaleBy(g, &hit->push, average);
      PushToDirectionAndDepth(g, hit);
    }
    if (int32_t(i) != kept) {
      CopyHit(g, &out[kept], hit);
    }
    kept++;
  }

  if (kept <= 1) {
    CopyHit(g, summary, out);
    return uint32_t(kept);
  }
  // Surface and key are the last hit's.
  *summary = CollisionHit{};
  for (int32_t i = 0; i < kept; i++) {
    const CollisionHit* hit = &out[i];
    if ((hit->surface & kSurfaceKinds) == 0) {
      continue;
    }
    Add(g, &summary->point, &hit->point);
    Add(g, &summary->normal, &hit->normal);
    Add(g, &summary->push, Scaled(g, &t->sum, &hit->push, hit->depth));
    summary->surface = hit->surface;
    summary->key = hit->key;
  }
  ScaleBy(g, &summary->point, 1.0f / AsFloat(kept));
  Normalize(g, &summary->normal);
  PushToDirectionAndDepth(g, summary);
  return uint32_t(kept);
}

namespace {

// A slow spinning car on the ground meeting it square on skips the first
// query's response.
bool SkipsGroundHit(Guest& g, CollisionObject* object, const CollisionHit* summary,
                    bool first_query) {
  const Vector* direction = VelocityDirection(g, object->body);
  if (!first_query) {
    return false;
  }
  const double along = std::fabs(Dot(g, &summary->normal, direction));
  const uint32_t flags = object->body->flags;
  if ((flags & 1) == 0 || (flags & 2) == 0) {
    return false;
  }
  const float speed = std::fabs(Speed(g, object->body));
  if (!(speed < kSpinSpeed)) {
    return false;
  }
  return along > double(kSpinAlong);
}

// CollisionObject::Respond's temporaries.
struct RespondLocals {
  Vector rolling;        // +80: turns the body
  Vector impulse;        // +96
  Vector friction;       // +112, first the summary's push-out
  CollisionHit summary;  // +128
  Vector scaled;         // +208
  Vector scaled_add;     // +224
  Vector scaled_sub;     // +240
  Vector scaled_roll;    // +256
};

// Surface values: C bounce, D rolling push (falls off with speed), A friction
// (or the shape's own), B the friction's share of the rolling push.
void RespondToHit(Guest& g, RespondLocals* t, CollisionObject* object, CollisionHit* hit,
                  float speed) {
  const uint32_t surface = hit->surface & kSurfaceKinds;
  RigidBody* body = object->body;
  if (surface & kSurfaceWall) {
    hit->point.y = CenterOfMass(g, body)->y;
  }
  const float strength = game::RigidBodyContactImpulse(g, body, &hit->point, &hit->push);
  if (!(strength > 0.0f)) {
    return;
  }

  float bounce = float(SurfaceValue(g, sub_820BC378, surface) + kBounceBase) * 0.5f;  // OfC
  if (bounce < 0.0f) {
    bounce = 0.0f;
  } else if (bounce > 1.0f) {
    bounce = 1.0f;
  }
  const float push = (bounce + 1.0f) * strength;
  Copy(g, &t->impulse, Scaled(g, &t->scaled, &hit->push, push));

  float friction = ShapeFriction(g, object->template_shape);
  friction = SurfaceValue(g, sub_820BC388, surface) + friction;  // OfA
  if (object->friction_from_shape != 0) {
    friction = ShapeFriction(g, object->template_shape);
  }
  const double falloff = Pow(g, kFrictionFalloff, speed);
  if ((surface & kSurfaceNoRolling) == 0) {
    const float rolling = SurfaceValue(g, sub_820BC380, surface) * float(falloff);  // OfD
    Copy(g, &t->rolling, Scaled(g, &t->scaled_roll, &t->impulse, rolling));
  }
  if (friction > 0.0f) {
    game::RigidBodyFrictionImpulse(g, &t->friction, body, &hit->point, &hit->push, push, friction);
    const float share = SurfaceValue(g, sub_820BC390, surface);  // OfB
    if (surface & kSurfaceSubtractsFriction) {
      Subtract(g, &t->impulse, &t->friction);
      Subtract(g, &t->rolling, Scaled(g, &t->scaled_sub, &t->friction, share));
    } else {
      Add(g, &t->impulse, &t->friction);
      Add(g, &t->rolling, Scaled(g, &t->scaled_add, &t->friction, share));
    }
  }
  AddForce(g, body, &t->impulse);
  AddTorqueAt(g, body, &t->rolling, &hit->point);
  game::RigidBodyApplyImpulses(g, body, 1.0);

  // The surface word stands in for the other object.
  Contact* contact = NewContact(g);
  if (contact == nullptr) {
    return;
  }
  contact->next.address = object->contacts;
  object->contacts = AddressOf(contact);
  contact->other.address = hit->surface & kContactSurfaceBits;
  contact->strength = strength;
  contact->other_groups = hit->surface;
  Copy(g, &contact->point, &hit->point);
  Copy(g, &contact->direction, &hit->normal);
  Copy(g, reinterpret_cast<Vector*>(contact->unknown_48), &hit->push);
}

}  // namespace

// CollisionObject::Respond: merges the hits, pushes out by the summary, then
// responds to each merged hit.
void game::CollisionObjectRespond(Guest& g, CollisionObject* object, const CollisionHit* hits,
                                  uint32_t count, bool first_query) {
  GuestFrame<RespondLocals, 416> t(g);
  Scalar(g);
  t->summary.point.w = 0.0f;
  t->summary.normal.w = 0.0f;
  t->summary.push.w = 0.0f;
  CollisionHit* merged = MergedHits(g);
  const uint32_t kept = CollisionRecordsMerge(g, merged, &t->summary, hits, count);
  bool skip = false;
  if (kept != 0) {
    const uint32_t surface = t->summary.surface & kSurfaceKinds;
    skip = SkipsGroundHit(g, object, &t->summary, first_query);
    if (object->push_out_groups & surface) {
      CollisionObjectTranslate(
          g, object, Scaled(g, &t->friction, &t->summary.push, t->summary.depth));
    }
  }
  const float speed = Speed(g, object->body);
  for (uint32_t i = 0; i < kept; i++) {
    CollisionHit* hit = &merged[i];
    t->rolling = Vector{0.0f, 0.0f, 0.0f, 0.0f};
    t->impulse.w = 0.0f;
    if ((object->response_groups & hit->surface & kSurfaceKinds) == 0 || skip) {
      continue;
    }
    RespondToHit(g, t.get(), object, hit, speed);
  }
}

// CollisionObject::Collide: walls, then ground, through the query pointers.
void game::CollisionObjectCollide(Guest& g, CollisionObject* object) {
  guest::StackFrame frame(g.ctx, 128);
  CollisionHit* hits = QueryHits(g);
  uint32_t count = g.CallAddress(*At<u32_be>(kWallQuery), hits, &object->shape,
                                 object->collides_with);
  if (count != 0) {
    CollisionObjectRespond(g, object, hits, count, true);
  }
  Shape* current = CurrentShape(g, &object->shape);
  count = g.CallAddress(*At<u32_be>(kGroundQuery), hits, current, object->collides_with);
  if (count != 0) {
    CollisionObjectRespond(g, object, hits, count, false);
  }
}

// CollisionObject::DeletingDestructor: flag bit 1 an array (destroyed from
// the last), bit 0 free. Returns the block.
uint32_t game::CollisionObjectDeletingDestructor(Guest& g, CollisionObject* object,
                                                 uint32_t flags) {
  if (flags & 2) {
    const uint32_t block = AddressOf(object) - kArrayCount;
    const int32_t count = int32_t(uint32_t(*At<u32_be>(block)));
    for (int32_t i = count - 1; i >= 0; i--) {
      g.Call(sub_820B79E0, &object[i]);  // CollisionObject::~CollisionObject
    }
    if (flags & 1) {
      DeleteArray(g, block);
    }
    return block;
  }
  g.Call(sub_820B79E0, object);
  if (flags & 1) {
    Delete(g, AddressOf(object));
  }
  return AddressOf(object);
}

// --- World

namespace {

void LinkFreeList(CollisionWorld* world) {
  world->free = world->objects;
  for (uint32_t i = 0; i < world->object_count; i++) {
    CollisionObject* objects = world->objects;
    if (i < world->object_count - 1) {
      objects[i].next = &objects[i + 1];
    } else {
      objects[world->object_count - 1].next = nullptr;
    }
    objects = World()->objects;
    objects[i].previous = i > 0 ? &objects[i - 1] : nullptr;
  }
}

}  // namespace

// CollisionWorld::Reset
void game::CollisionWorldReset(Guest& g) {
  CollisionWorld* world = World();
  world->updating = 0;
  world->query_capacity = kQueryHits;
  world->active = nullptr;
  LinkFreeList(world);
  world->active_count = 0;
  world->pair_count = 0;
  world->contacts_used = 0;
  g.Call(sub_820BC398);  // CollisionWorld::ResetSurfaces
}

// CollisionWorld::Destroy
void game::CollisionWorldDestroy(Guest& g) {
  if (CollisionObject* objects = World()->objects) {
    const uint32_t count = *At<u32_be>(AddressOf(objects) - kArrayCount);
    if (count != 0) {
      g.CallVirtual(objects, 0, 3u);  // Deleting destructor: array, free.
    } else {
      DeleteArray(g, AddressOf(objects) - kArrayCount);
    }
  }
  World()->objects = nullptr;
  DeleteArray(g, World()->pairs.address);
  World()->pairs = nullptr;
  DeleteArray(g, World()->contacts.address);
  World()->contacts = nullptr;
  Delete(g, *At<u32_be>(kWorld));
  *At<u32_be>(kWorld) = 0;
}

namespace {

// An overflowing size asks for 0xFFFFFFFF bytes, as the original.
uint32_t NewRecords(Guest& g, uint32_t count, uint32_t size, uint32_t limit, bool header) {
  uint32_t bytes = count <= limit ? count * size : 0xFFFFFFFF;
  if (header) {
    bytes = bytes <= 0xFFFFFFFF - kArrayCount ? bytes + kArrayCount : 0xFFFFFFFF;
  }
  return NewArray(g, bytes);
}

void ClearHitWs(CollisionHit* hits, int32_t count) {
  for (int32_t i = 0; i < count; i++) {
    hits[i].point.w = 0.0f;
    hits[i].normal.w = 0.0f;
    hits[i].push.w = 0.0f;
  }
}
void ClearContactWs(Contact* contacts, int32_t count) {
  for (int32_t i = 0; i < count; i++) {
    contacts[i].point.w = 0.0f;
    contacts[i].direction.w = 0.0f;
    reinterpret_cast<Vector*>(contacts[i].unknown_48)->w = 0.0f;
  }
}

}  // namespace

// CollisionWorld::Create: query hits are twice the capacity (raw, then
// merged). Doesn't handle a caller's buffer (never in play).
void game::CollisionWorldCreate(Guest& g, uint32_t objects, uint32_t pairs, uint32_t contacts) {
  *At<u32_be>(kWorld) = New(g, sizeof(CollisionWorld));
  World()->buffer = 0;
  World()->updating = 0;
  World()->query_capacity = kQueryHits;
  World()->object_count = objects;

  const uint32_t count = World()->object_count;
  const uint32_t block = NewRecords(g, count, sizeof(CollisionObject), 0xCCCCCC, true);
  CollisionObject* array = nullptr;
  if (block != 0) {
    *At<u32_be>(block) = count;
    array = At<CollisionObject>(block + kArrayCount);
    for (int32_t i = 0; i < int32_t(count); i++) {
      g.Call(sub_820B7988, &array[i]);  // CollisionObject::CollisionObject
    }
  }
  World()->objects = array;
  World()->active = nullptr;
  LinkFreeList(World());
  World()->active_count = 0;

  World()->pair_capacity = pairs;
  World()->pairs.address = NewRecords(g, World()->pair_capacity, sizeof(CollisionPair), 0x7FFFFFF,
                                      false);
  World()->pair_count = 0;

  const uint32_t hit_count = World()->query_capacity * 2;
  const uint32_t hits = NewRecords(g, hit_count, sizeof(CollisionHit), 0x3333333, false);
  if (hits != 0) {
    ClearHitWs(At<CollisionHit>(hits), int32_t(hit_count));
  }
  World()->hits.address = hits;
  World()->merged_hits.address = World()->hits.address + World()->query_capacity * 80;

  World()->contact_capacity = contacts;
  const uint32_t contact_count = World()->contact_capacity;
  const uint32_t pool = NewRecords(g, contact_count, sizeof(Contact), 0x3333333, false);
  if (pool != 0) {
    ClearContactWs(At<Contact>(pool), int32_t(contact_count));
  }
  World()->contacts.address = pool;
  World()->contacts_used = 0;
  World()->step = kWorldStep;
  g.Call(sub_820BC398);  // CollisionWorld::ResetSurfaces
  *At<u32_be>(kWallQuery) = kNoQuery;
  *At<u32_be>(kGroundQuery) = kDefaultGroundQuery;
  World()->callback = kDefaultCallback;
}

// CollisionWorld::SetQueryCapacity
void game::CollisionWorldSetQueryCapacity(Guest& g, uint32_t n) {
  World()->query_capacity = n;
  DeleteArray(g, World()->hits.address);
  uint32_t hits;
  if (World()->buffer != 0) {
    // Never in play.
    hits = World()->buffer;
    ClearHitWs(At<CollisionHit>(hits), int32_t(World()->query_capacity * 2));
  } else {
    const uint32_t count = World()->query_capacity * 2;
    hits = NewRecords(g, count, sizeof(CollisionHit), 0x3333333, false);
    if (hits != 0) {
      ClearHitWs(At<CollisionHit>(hits), int32_t(count));
    }
  }
  World()->hits.address = hits;
  World()->merged_hits.address = World()->hits.address + World()->query_capacity * 80;
}

// CollisionWorld::Setup: the world for a race.
void game::CollisionWorldSetup(Guest& g) {
  CollisionWorldCreate(g, kObjects, kPairs, kContacts);
  g.Call(sub_820B8600, kTrackWallHits);    // Collision::SetGlobal78
  g.Call(sub_820B8610, kTrackGroundHits);  // Collision::SetGlobal7C
  g.Call(sub_820B8620, kTrackCallback);    // CollisionWorld::SetCallback
  CollisionWorldSetQueryCapacity(g, kQueryHits);
  constexpr uint32_t kA = 0x02000000, kB = 0x01000000, kC = 0x04000000;
  SetSurfaceValue(g, sub_820BC1F0, kA, 0.0f);  // SetC
  SetSurfaceValue(g, sub_820BC1F0, kB, 0.0f);
  SetSurfaceValue(g, sub_820BC1F0, kC, 0.0f);
  SetSurfaceValue(g, sub_820BC238, kA, 0.0f);  // SetD
  SetSurfaceValue(g, sub_820BC238, kB, 1.0f);
  SetSurfaceValue(g, sub_820BC238, kC, 1.0f);
  SetSurfaceValue(g, sub_820BC160, kA, 0.0f);  // SetA
  SetSurfaceValue(g, sub_820BC160, kB, 0.5f);
  SetSurfaceValue(g, sub_820BC160, kC, kWallFrictionGround);
  SetSurfaceValue(g, sub_820BC1A8, kA, 0.0f);  // SetB
  SetSurfaceValue(g, sub_820BC1A8, kB, 0.0f);
  SetSurfaceValue(g, sub_820BC1A8, kC, 0.0f);
}

// --- Pairs

// CollisionWorld::HasPair: either order.
bool game::CollisionWorldHasPair(CollisionObject* a, CollisionObject* b) {
  CollisionWorld* world = World();
  for (uint32_t i = 0; i < world->pair_count; i++) {
    const CollisionPair& pair = world->pairs[i];
    if (pair.a == a && pair.b == b) {
      return true;
    }
    if (pair.a == b && pair.b == a) {
      return true;
    }
  }
  return false;
}

namespace {

// A pair's links in its objects' lists: on A's side previous +0, next +8;
// on B's previous +4, next +12. A neighbor holds the object as its A or B.
struct PairLinks {
  ptr<CollisionPair> previous_a;
  ptr<CollisionPair> previous_b;
  ptr<CollisionPair> next_a;
  ptr<CollisionPair> next_b;
};
GUEST_SIZE(PairLinks, 16);

PairLinks* Links(CollisionPair* pair) { return reinterpret_cast<PairLinks*>(pair->unknown_0); }

void SetNextOf(CollisionPair* neighbor, CollisionObject* object, CollisionPair* to) {
  if (neighbor->a == object) {
    Links(neighbor)->next_a = to;
  } else {
    Links(neighbor)->next_b = to;
  }
}
void SetPreviousOf(CollisionPair* neighbor, CollisionObject* object, CollisionPair* to) {
  if (neighbor->a == object) {
    Links(neighbor)->previous_a = to;
  } else {
    Links(neighbor)->previous_b = to;
  }
}

}  // namespace

// CollisionWorld::UnlinkPair
void game::CollisionWorldUnlinkPair(Guest& g, CollisionPair* pair) {
  PairLinks* links = Links(pair);
  if (CollisionPair* previous = links->previous_a) {
    SetNextOf(previous, pair->a, links->next_a);
  } else {
    SetPairListHead(g, pair->a, links->next_a);
  }
  if (CollisionPair* previous = links->previous_b) {
    SetNextOf(previous, pair->b, links->next_b);
  } else {
    SetPairListHead(g, pair->b, links->next_b);
  }
  if (CollisionPair* next = links->next_a) {
    SetPreviousOf(next, pair->a, links->previous_a);
  }
  if (CollisionPair* next = links->next_b) {
    SetPreviousOf(next, pair->b, links->previous_b);
  }
}

// CollisionWorld::MovePair
void game::CollisionWorldMovePair(Guest& g, CollisionPair* pair, CollisionPair* slot) {
  PairLinks* links = Links(pair);
  if (CollisionPair* previous = links->previous_a) {
    SetNextOf(previous, pair->a, slot);
  } else {
    SetPairListHead(g, pair->a, slot);
  }
  if (CollisionPair* previous = links->previous_b) {
    SetNextOf(previous, pair->b, slot);
  } else {
    SetPairListHead(g, pair->b, slot);
  }
  if (CollisionPair* next = links->next_a) {
    SetPreviousOf(next, pair->a, slot);
  }
  if (CollisionPair* next = links->next_b) {
    SetPreviousOf(next, pair->b, slot);
  }
  Memcpy(g, slot, pair, sizeof(CollisionPair));
}

namespace {

CollisionPair* LastPairOf(Guest& g, CollisionObject* object) {
  CollisionPair* last = nullptr;
  for (CollisionPair* pair = At<CollisionPair>(PairListHead(g, object)); pair != nullptr;) {
    last = pair;
    pair = pair->a == object ? Links(pair)->next_a : Links(pair)->next_b;
  }
  return last;
}

}  // namespace

// CollisionWorld::LinkPair: appended to both objects' lists.
void game::CollisionWorldLinkPair(Guest& g, CollisionPair* pair, CollisionObject* a,
                                  CollisionObject* b) {
  pair->next_check_time = 0.0f;
  pair->b = b;
  pair->a = a;
  PairLinks* links = Links(pair);
  links->next_a = nullptr;
  links->next_b = nullptr;
  pair->separating_faces = 0;

  CollisionPair* last = LastPairOf(g, a);
  links->previous_a = last;
  if (last == nullptr) {
    SetPairListHead(g, pair->a, pair);
  } else {
    SetNextOf(last, pair->a, pair);
  }
  CollisionObject* other = pair->b;
  last = LastPairOf(g, other);
  links->previous_b = last;
  if (last == nullptr) {
    SetPairListHead(g, pair->b, pair);
  } else {
    SetNextOf(last, pair->b, pair);
  }
}

// CollisionWorld::RemovePair: the last pair fills the slot.
void game::CollisionWorldRemovePair(Guest& g, uint32_t index) {
  CollisionPair* pair = &World()->pairs[index];
  CollisionWorldUnlinkPair(g, pair);
  CollisionWorld* world = World();
  const uint32_t count = world->pair_count;
  if (count - 1 > index) {
    CollisionWorldMovePair(g, &world->pairs[count - 1], pair);
    world = World();
  }
  world->pair_count = world->pair_count - 1;
}

// CollisionWorld::RemovePairsByGroups: keeps pairs that still collide the
// other way.
void game::CollisionWorldRemovePairsByGroups(Guest& g, CollisionObject* object, uint32_t groups) {
  CollisionWorld* world = World();
  CollisionPair* pair = world->pairs;
  for (uint32_t i = 0; i < world->pair_count; i++) {
    CollisionObject* a = pair->a;
    CollisionObject* b = pair->b;
    bool remove = false;
    if (a == object) {
      remove = (b->groups & groups) != 0 && (a->groups & b->collides_with) == 0;
    } else if (b == object) {
      remove = (a->groups & groups) != 0 && (a->collides_with & b->groups) == 0;
    }
    if (remove) {
      // The last pair moved into this slot.
      CollisionWorldRemovePair(g, i);
      world = World();
      i--;
    } else {
      pair++;
    }
  }
}

// CollisionWorld::RemovePairsOf
void game::CollisionWorldRemovePairsOf(Guest& g, CollisionObject* object) {
  CollisionWorld* world = World();
  CollisionPair* pair = world->pairs;
  for (uint32_t i = 0; i < world->pair_count; i++) {
    if (pair->a == object || pair->b == object) {
      CollisionWorldRemovePair(g, i);
      world = World();
      i--;
    } else {
      pair++;
    }
  }
}

// CollisionWorld::AddPairs: skips objects with the same owner (unknown_268).
void game::CollisionWorldAddPairs(Guest& g, CollisionObject* object, uint32_t groups) {
  CollisionWorld* world = World();
  for (CollisionObject* other = world->active; other != nullptr; other = other->next) {
    if (other == object || (other->groups & groups) == 0) {
      continue;
    }
    if (object->unknown_268 == other->unknown_268 && object->unknown_268 != 0) {
      continue;
    }
    if (CollisionWorldHasPair(object, other)) {
      continue;
    }
    CollisionPair* pair = &world->pairs[world->pair_count];
    pair->next_check_time = 0.0f;
    world->pair_count = world->pair_count + 1;
    CollisionWorldLinkPair(g, pair, object, other);
    world = World();
  }
}

// CollisionWorld::AddObject: assumes a free object exists.
CollisionObject* game::CollisionWorldAddObject(Guest& g, RigidBody* body, Shape* shape,
                                               uint32_t groups) {
  CollisionObject* object = World()->free;
  Unlink(g, object, &World()->free);
  Link(g, object, &World()->active);
  World()->active_count = World()->active_count + 1;
  CollisionObjectInit(g, object, body, shape, groups, World()->buffer);
  CollisionWorldAddPairs(g, object, object->collides_with);
  return object;
}

// CollisionWorld::RemoveObject
void game::CollisionWorldRemoveObject(Guest& g, CollisionObject* object) {
  Unlink(g, object, &World()->active);
  Link(g, object, &World()->free);
  World()->active_count = World()->active_count - 1;
  CollisionWorldRemovePairsOf(g, object);
}

// --- Update

// CollisionWorld::CollideAll
void game::CollisionWorldCollideAll(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
    if (object->unknown_272 == 0) {
      CollisionObjectCollide(g, object);
    }
  }
}

namespace {

// Wraps back an hour, with the pairs' times.
void AdvanceClock(double step) {
  Clock() = float(double(float(Clock())) + step);
  const float wrap = kClockWrap;
  const float clock = Clock();
  CollisionWorld* world = World();
  LastStep() = float(step);
  if (clock > wrap) {
    Clock() = clock - wrap;
    for (uint32_t i = 0; i < world->pair_count; i++) {
      CollisionPair& pair = world->pairs[i];
      pair.next_check_time = pair.next_check_time - wrap;
    }
  }
}

// CollisionWorld::SolvePairs' temporaries.
struct SolveLocals {
  Vector center_a;  // +80
  Vector center_b;  // +96
  Vector moved;     // +112
};

// On a touch, both objects collide with the track, then their bodies go back
// where they were.
bool SolvePair(Guest& g, SolveLocals* t, CollisionPair* pair) {
  if (pair->a->moved == 0 && pair->b->moved == 0 &&
      pair->next_check_time > float(Clock())) {
    return false;
  }
  const float next = game::CollisionPairNextCheckTime(g, pair);
  pair->next_check_time = next;
  Scalar(g);
  if (!(next < float(Clock()) + float(LastStep()))) {
    return false;
  }
  t->center_a.w = 0.0f;
  t->center_b.w = 0.0f;
  Copy(g, &t->center_a, CenterOfMass(g, pair->a->body));
  Copy(g, &t->center_b, CenterOfMass(g, pair->b->body));
  if (g.Call(sub_820BBC78, pair) == 0) {  // CollisionPair::Solve
    return false;
  }
  game::CollisionObjectCollide(g, pair->a);
  game::CollisionObjectCollide(g, pair->b);
  SetCenterOfMassPosition(g, pair->a->body, &t->center_a);
  SetCenterOfMassPosition(g, pair->b->body, &t->center_b);
  return true;
}

void ApplyPushOuts(Guest& g, SolveLocals* t) {
  for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
    Scalar(g);
    Vector& push = object->unknown_304;
    push.y = object->size.y * push.y;
    push.x = object->size.x * push.x;
    push.z = object->size.z * push.z;
    SetCenterOfMassPosition(g, object->body,
                            Sum(g, &t->moved, CenterOfMass(g, object->body), &push));
  }
}

}  // namespace

// CollisionWorld::SolvePairs: a second pass only after hits.
void game::CollisionWorldSolvePairs(Guest& g, double step) {
  GuestFrame<SolveLocals, 208> t(g);
  Scalar(g);
  AdvanceClock(step);
  for (int pass = 0; pass < 2; pass++) {
    for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
      CopyZero(g, &object->unknown_304);
    }
    CollisionWorld* world = World();
    const uint32_t count = world->pair_count;
    CollisionPair* pairs = world->pairs;
    uint32_t hits = 0;
    for (uint32_t i = 0; i < count; i++) {
      if (SolvePair(g, t.get(), &pairs[i])) {
        hits++;
      }
    }
    if (hits == 0) {
      return;
    }
    ApplyPushOuts(g, t.get());
  }
}

namespace {

// CollisionWorld::Update's temporaries.
struct UpdateLocals {
  uint8_t unknown_80[16];  // The push count as a double.
  Vector averaged;         // +96
  Vector scaled;           // +112
};

void ApplyPairPushes(Guest& g, UpdateLocals* t, CollisionObject* object) {
  RigidBody* body = object->body;
  AddForce(g, body, &object->unknown_160[0]);
  const float average = 1.0f / AsFloat(int64_t(uint32_t(object->push_count)));
  const Vector* averaged = Scaled(g, &t->averaged, &object->unknown_160[1], average);
  AddTorque(g, object->body, Scaled(g, &t->scaled, averaged, object->torque_scale));
  game::RigidBodyApplyImpulses(g, object->body, 1.0);
}

}  // namespace

// CollisionWorld::Update: step 0.0 when the cars don't collide with each
// other.
void game::CollisionWorldUpdate(Guest& g, double step) {
  GuestFrame<UpdateLocals, 176> t(g);
  World()->contacts_used = 0;
  World()->updating = 1;
  for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
    if (object->keep_placement == 0) {
      CollisionShapePlace(g, &object->shape, BodyMatrix(g, object->body));
    }
    object->contacts = 0;
  }
  Scalar(g);
  if (step != 0.0) {
    CollisionWorldSolvePairs(g, step);
  }
  CollisionWorldCollideAll(g);
  for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
    if (object->contacts != 0 && object->push_count != 0) {
      ApplyPairPushes(g, t.get(), object);
    }
  }
  for (CollisionObject* object = World()->active; object != nullptr; object = object->next) {
    object->moved = 0;
    if (object->push_count != 0) {
      CopyZero(g, &object->unknown_160[0]);
      CopyZero(g, &object->unknown_160[1]);
      object->push_count = 0;
    }
  }
  World()->updating = 0;
}

// --- Overrides

#define SBX_COLLISION_WORLD_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();                      \
  if (!On()) {                              \
    __imp__##name(ctx, base);               \
    return;                                 \
  }                                         \
  Guest g(ctx, base);

// CollisionObject::ResetTransform
extern "C" REX_FUNC(sub_820B7838) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B7838)
  game::CollisionObjectResetTransform(g, At<CollisionObject>(ctx.r3.u32));
}

// CollisionObject::Init: r7 the world's buffer.
extern "C" REX_FUNC(sub_820B78A0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B78A0)
  game::CollisionObjectInit(g, At<CollisionObject>(ctx.r3.u32), At<RigidBody>(ctx.r4.u32),
                            At<game::Shape>(ctx.r5.u32), ctx.r6.u32, ctx.r7.u32);
}

// CollisionObject::Translate
extern "C" REX_FUNC(sub_820B7A00) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B7A00)
  game::CollisionObjectTranslate(g, At<CollisionObject>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// CollisionObject::AddContact
extern "C" REX_FUNC(sub_820B7AF0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B7AF0)
  ctx.r3.u64 = AddressOf(game::CollisionObjectAddContact(g, At<CollisionObject>(ctx.r3.u32)));
}

// CollisionObject::AccumulateForce
extern "C" REX_FUNC(sub_820B7C90) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B7C90)
  game::CollisionObjectAccumulateForce(g, At<CollisionObject>(ctx.r3.u32),
                                       At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// CollisionRecords::Merge
extern "C" REX_FUNC(sub_820B7D68) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B7D68)
  ctx.r3.u64 = game::CollisionRecordsMerge(g, At<CollisionHit>(ctx.r3.u32),
                                           At<CollisionHit>(ctx.r4.u32),
                                           At<CollisionHit>(ctx.r5.u32), ctx.r6.u32);
}

// CollisionObject::Respond: r6 points at a word, nonzero for the first query.
extern "C" REX_FUNC(sub_820B8060) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8060)
  game::CollisionObjectRespond(g, At<CollisionObject>(ctx.r3.u32), At<CollisionHit>(ctx.r4.u32),
                               ctx.r5.u32, *At<u32_be>(ctx.r6.u32) != 0);
}

// CollisionObject::Collide
extern "C" REX_FUNC(sub_820B83E0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B83E0)
  game::CollisionObjectCollide(g, At<CollisionObject>(ctx.r3.u32));
}

// CollisionObject::DeletingDestructor (slot 0)
extern "C" REX_FUNC(sub_820B8FA0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8FA0)
  ctx.r3.u64 = game::CollisionObjectDeletingDestructor(g, At<CollisionObject>(ctx.r3.u32),
                                                        ctx.r4.u32);
}

// CollisionWorld::Reset, Destroy, CollideAll
extern "C" REX_FUNC(sub_820B8480) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8480)
  game::CollisionWorldReset(g);
}

extern "C" REX_FUNC(sub_820B8550) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8550)
  game::CollisionWorldDestroy(g);
}

extern "C" REX_FUNC(sub_820B8888) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8888)
  game::CollisionWorldCollideAll(g);
}

// CollisionWorld::SolvePairs, Update
extern "C" REX_FUNC(sub_820B8648) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8648)
  game::CollisionWorldSolvePairs(g, ctx.f1.f64);
}

extern "C" REX_FUNC(sub_820B9158) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B9158)
  game::CollisionWorldUpdate(g, ctx.f1.f64);
}

// CollisionWorld::RemovePair
extern "C" REX_FUNC(sub_820B8920) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8920)
  game::CollisionWorldRemovePair(g, ctx.r3.u32);
}

// CollisionWorld::RemovePairsByGroups
extern "C" REX_FUNC(sub_820B8990) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8990)
  game::CollisionWorldRemovePairsByGroups(g, At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}

// CollisionWorld::RemovePairsOf, RemoveObject
extern "C" REX_FUNC(sub_820B8A40) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8A40)
  game::CollisionWorldRemovePairsOf(g, At<CollisionObject>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820B92D8) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B92D8)
  game::CollisionWorldRemoveObject(g, At<CollisionObject>(ctx.r3.u32));
}

// CollisionWorld::HasPair
extern "C" REX_FUNC(sub_820B8AB8) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8AB8)
  ctx.r3.u64 = game::CollisionWorldHasPair(At<CollisionObject>(ctx.r3.u32),
                                           At<CollisionObject>(ctx.r4.u32))
                   ? 1
                   : 0;
}

// CollisionWorld::Create: r6 a buffer (0 in play); with one the original runs.
extern "C" REX_FUNC(sub_820B8BC0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B8BC0)
  if (ctx.r6.u32 != 0) {
    __imp__sub_820B8BC0(ctx, base);
    return;
  }
  game::CollisionWorldCreate(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// CollisionWorld::SetQueryCapacity
extern "C" REX_FUNC(sub_820B9028) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B9028)
  game::CollisionWorldSetQueryCapacity(g, ctx.r3.u32);
}

// CollisionWorld::AddPairs
extern "C" REX_FUNC(sub_820B9340) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B9340)
  game::CollisionWorldAddPairs(g, At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}

// CollisionWorld::AddObject: with no free object (never in play) the
// original runs.
extern "C" REX_FUNC(sub_820B9400) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820B9400)
  if (World()->free == nullptr) {
    __imp__sub_820B9400(ctx, base);
    return;
  }
  ctx.r3.u64 = AddressOf(game::CollisionWorldAddObject(g, At<RigidBody>(ctx.r3.u32),
                                                       At<game::Shape>(ctx.r4.u32), ctx.r5.u32));
}

// CollisionWorld::UnlinkPair
extern "C" REX_FUNC(sub_820BBA88) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820BBA88)
  game::CollisionWorldUnlinkPair(g, At<CollisionPair>(ctx.r3.u32));
}

// CollisionWorld::MovePair
extern "C" REX_FUNC(sub_820BBB78) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820BBB78)
  game::CollisionWorldMovePair(g, At<CollisionPair>(ctx.r3.u32), At<CollisionPair>(ctx.r4.u32));
}

// CollisionWorld::LinkPair
extern "C" REX_FUNC(sub_820BBEB0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820BBEB0)
  game::CollisionWorldLinkPair(g, At<CollisionPair>(ctx.r3.u32), At<CollisionObject>(ctx.r4.u32),
                               At<CollisionObject>(ctx.r5.u32));
}

// CollisionWorld::Setup
extern "C" REX_FUNC(sub_820FF3A0) {
  SBX_COLLISION_WORLD_FALLBACK(sub_820FF3A0)
  game::CollisionWorldSetup(g);
}
