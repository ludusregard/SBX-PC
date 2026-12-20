// The physics', vehicle's, scene pools' and race data's small accessors.
//
// Vector temporaries stay on the guest stack in the original's order, so
// every float comes out the same.

#include "game/vehicle_accessors.h"

#include "base/settings.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/vehicle.h"
#include "game/scene_models.h"
#include "renderer/buffers.h"

#include <iterator>

#include <simde/x86/sse4.1.h>


namespace {
using game::StagesHasNext;
using game::StagePairAt;
using game::ScenePoolSetList;
using game::CarSceneList;
using game::RaceEntryAddPart;
using game::RaceEntriesAt;
using game::RaceEntriesAdd;

using game::BoxShape;
using game::Car;
using game::CarAxle;
using game::CarScene;
using game::CarSceneItem;
using game::CollisionObject;
using game::CollisionWorld;
using game::Contact;
using game::Matrix;
using game::PoolNode;
using game::PoolNodeList;
using game::RaceData;
using game::RaceEntries;
using game::RaceEntry;
using game::Racers;
using game::RigidBody;
using game::RoutePosition;
using game::ScenePoolObjectHeader;
using game::ScenePoolSet;
using game::Stage;
using game::Stages;
using game::Vector;
using game::Vehicle;
using game::VehicleDynamics;
using game::Wheel;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// The collision world's two current objects.
constexpr uint32_t kCollisionCurrentA = 0x826B2A58;
constexpr uint32_t kCollisionCurrentB = 0x826B2A5C;

constexpr float kZero = 0.0f;
constexpr float kOne = 1.0f;
constexpr float kTwo = 2.0f;
constexpr float kFrameTime = 1.0f / 30.0f;
constexpr float kKmhPerMs = 3.6f;

struct Pair {
  u16_be first, second;
};
GUEST_SIZE(Pair, 4);
constexpr int kPairs = 5;  // The lists of pairs these walk.

// The collision world's 68-byte record.
struct CollisionRecord {
  u32_be words[17];
};


// Flush to zero off for the scalar float steps that follow, as the original sets it.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// --- The vector library (matrix_math.cpp) ---

void Copy(Guest& g, Vector* to, const Vector* from) { *to = *from; }
// All four lanes, w first set to 0.0.
Vector* Scaled(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::Scaled(*out, *v, by);
  return out;
}
Vector* Sum(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Sum(*out, *a, *b);
  return out;
}
Vector* Difference(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Difference(*out, *a, *b);
  return out;
}
Vector* Cross(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Cross(*out, *a, *b);
  return out;
}
// Returns what the library's add leaves in r3 (v).
uint32_t AddTo(Guest& g, Vector* v, const Vector* offset) {
  Scalar(g);
  game::vec::AddTo(*v, *offset);
  return guest::AddressOf(v);
}
Vector* Rotate(Guest& g, Vector* out, const Matrix* matrix, const Vector* v) {
  Scalar(g);
  game::vec::Rotate(*out, *matrix, *v);
  return out;
}
void SetTranslation(Guest& g, Matrix* matrix, const Vector* v) {
  Scalar(g);
  game::vec::SetTranslation(*matrix, *v);
}
double Dot(Guest& g, const Vector* a, const Vector* b) {
  Scalar(g);
  return double(game::vec::Dot(*a, *b));  // Vec3::DotOf
}
double Sqrt(Guest& g, double x) {
  Scalar(g);
  return double(game::vec::Sqrt(x));  // sqrtf
}

}  // namespace

namespace game {

// --- The rigid body ---

// Also sets the weight.
void RigidBodySetGravity(Guest& g, RigidBody* body, const Vector* gravity) {
  struct Locals {
    Vector weight;
  };
  GuestFrame<Locals> t(g, 128);
  Copy(g, &body->unknown_480, gravity);
  Vector* weight = Scaled(g, &t->weight, gravity, double(float(body->mass)));
  Copy(g, &body->unknown_496, weight);
}

// Also sets the inverse mass (0.0 for a fixed body) and the weight.
void RigidBodySetMass(Guest& g, RigidBody* body, double mass) {
  struct Locals {
    Vector weight;
  };
  GuestFrame<Locals> t(g, 112);
  Scalar(g);
  body->mass = float(mass);
  body->inverse_mass = float(double(kOne) / mass);
  if (body->fixed) {
    body->inverse_mass = kZero;
  }
  Vector* weight = Scaled(g, &t->weight, &body->unknown_480, mass);
  Copy(g, &body->unknown_496, weight);
}

// Moves the orientation's position to the origin plus the offset turned.
void RigidBodySetCenterOfMass(Guest& g, RigidBody* body, const Vector* offset) {
  struct Locals {
    Vector center;   // +80
    Vector turned;   // +96
    Vector scratch;  // +112
  };
  GuestFrame<Locals> t(g, 176);
  Copy(g, &body->unknown_192, offset);
  Copy(g, &t->turned, Rotate(g, &t->scratch, &body->orientation, &body->unknown_192));
  SetTranslation(g, &body->orientation, Sum(g, &t->scratch, &body->position, &t->turned));
  const Vector& position = body->orientation.position;
  t->center.x = position.x;
  t->center.y = position.y;
  t->center.w = kZero;
  t->center.z = position.z;
  Copy(g, &body->unknown_16, &t->center);
}

// How fast the body may close in on another.
float RigidBodyMaxSpeed(const RigidBody* body) { return body->fixed ? kZero : float(body->unknown_48); }
float RigidBodyMaxSpeed(Guest& g, const RigidBody* body) {
  Scalar(g);
  return RigidBodyMaxSpeed(body);
}

Vector* RigidBodyPointVelocity(Guest& g, Vector* out, const RigidBody* body, const Vector* point) {
  struct Locals {
    Vector offset;
    Vector spin;
  };
  GuestFrame<Locals> t(g, 144);
  Difference(g, &t->offset, point, &body->unknown_16);
  Vector* spin = Cross(g, &t->spin, &body->angular_velocity, &t->offset);
  Sum(g, out, &body->velocity, spin);
  return out;
}

void RigidBodyAddForce(Guest& g, RigidBody* body, const Vector* force) {
  AddTo(g, &body->force, force);
}
void RigidBodyAddTorque(Guest& g, RigidBody* body, const Vector* torque) {
  AddTo(g, &body->torque, torque);
}

void RigidBodyAddForceAt(Guest& g, RigidBody* body, const Vector* force, const Vector* point) {
  struct Locals {
    Vector offset;
    Vector torque;
  };
  GuestFrame<Locals> t(g, 144);
  Difference(g, &t->offset, point, &body->unknown_16);
  Cross(g, &t->torque, &t->offset, force);
  AddTo(g, &body->torque, &t->torque);
  AddTo(g, &body->force, force);
}

// Returns AddTo's r3: a recompiled caller tail-calls this.
uint32_t RigidBodyAddTorqueAt(Guest& g, RigidBody* body, const Vector* force,
                              const Vector* point) {
  struct Locals {
    Vector offset;
    Vector torque;
  };
  GuestFrame<Locals> t(g, 144);
  Difference(g, &t->offset, point, &body->unknown_16);
  Cross(g, &t->torque, &t->offset, force);
  return AddTo(g, &body->torque, &t->torque);
}

// --- The wheels' slip ---

// Temporaries at +80 of a frame of the caller's size, as Vehicle::WheelSlip
// and SlipWheelValue lay them out.
double VehicleWheelSlipSpeed(Guest& g, VehicleDynamics* vehicle, uint32_t w, uint32_t frame_size) {
  struct Temporaries {
    Vector rolling;         // +80
    Vector ground;          // +96: along the wheel (x), across it (z).
    Vector velocity;        // +112
    Vector slip;            // +128
    Vector point_velocity;  // +144
  };
  GuestFrame<Temporaries> t(g, frame_size);
  const Wheel& wheel = *Element<Wheel>(AddressOf(vehicle->wheels), w);
  const CarAxle& axle = **Element<ptr<CarAxle>>(AddressOf(vehicle->wheel_axle_data), w);
  t->velocity.w = kZero;
  t->rolling.w = kZero;
  t->ground.w = kZero;
  t->rolling.y = kZero;
  t->rolling.x = axle.radius * wheel.spin;
  t->rolling.z = kZero;
  Copy(g, &t->velocity, RigidBodyPointVelocity(g, &t->point_velocity, vehicle->body, &wheel.mount_point));
  t->ground.x = float(Dot(g, &t->velocity, &wheel.forward_axis));
  t->ground.y = kZero;
  t->ground.z = float(Dot(g, &t->velocity, &wheel.side_axis));
  Difference(g, &t->slip, &t->ground, &t->rolling);
  return Sqrt(g, Dot(g, &t->slip, &t->slip));
}

// 0.0 off the ground or under the threshold.
float VehicleWheelSlip(Guest& g, VehicleDynamics* vehicle, uint32_t wheel, double threshold) {
  Scalar(g);
  constexpr float kThresholdShare = 0.27777779f;  // 1 / 3.6: km/h to m/s.
  if (Element<Wheel>(AddressOf(vehicle->wheels), wheel)->on_ground == 0) {
    return kZero;
  }
  const double slip = VehicleWheelSlipSpeed(g, vehicle, wheel, 192);
  Scalar(g);
  return slip > double(float(threshold * double(kThresholdShare))) ? float(slip) : kZero;
}

// A NaN, once met, is kept.
float VehicleMaxWheelSlip(Guest& g, VehicleDynamics* vehicle, double threshold) {
  Scalar(g);
  float largest = kZero;
  for (uint32_t w = 0; w < 4; w++) {
    const float slip = VehicleWheelSlip(g, vehicle, w, threshold);
    Scalar(g);
    if (largest < slip) {
      largest = slip;
    }
  }
  return largest;
}

// --- The collision object ---

// Puts the object first in the world's active or free list.
void CollisionObjectLink(CollisionObject* object, guest::ptr<CollisionObject>* head) {
  if (CollisionObject* first = *head) {
    first->previous = object;
  }
  object->previous = nullptr;
  object->next = head->get();
  *head = object;
}

void CollisionObjectUnlink(CollisionObject* object, guest::ptr<CollisionObject>* head) {
  if (CollisionObject* previous = object->previous) {
    previous->next = object->next.get();
  } else {
    *head = object->next.get();
  }
  if (CollisionObject* next = object->next) {
    next->previous = object->previous.get();
  }
}

Contact* CollisionObjectFirstContact(CollisionObject* object, uint32_t groups) {
  for (Contact* contact = At<Contact>(object->contacts); contact != nullptr;
       contact = contact->next) {
    if (contact->other_groups & groups) {
      return contact;
    }
  }
  return nullptr;
}

// The world makes pairs only for new groups in the low 24 bits.
void CollisionObjectAddGroups(Guest& g, CollisionObject* object, uint32_t groups) {
  const uint32_t added = groups & ~uint32_t(object->collides_with);
  if (added == 0) {
    return;
  }
  object->collides_with = object->collides_with | groups;
  if (added & 0x00FFFFFF) {
    game::CollisionWorldAddPairs(g, object, added);
  }
}

void CollisionObjectRemoveGroups(Guest& g, CollisionObject* object, uint32_t groups) {
  const uint32_t removed = object->collides_with & groups;
  if (removed == 0) {
    return;
  }
  object->collides_with = object->collides_with & ~groups;
  if (removed & 0x00FFFFFF) {
    game::CollisionWorldRemovePairsByGroups(g, object, removed);
  }
}

// --- The collision world ---

CollisionWorld* TheCollisionWorld() { return At<CollisionWorld>(*At<u32_be>(kCollisionWorld)); }

Contact* CollisionWorldNewContact() {
  CollisionWorld* world = TheCollisionWorld();
  if (!(world->contacts_used < world->contact_capacity)) {
    return nullptr;
  }
  const uint32_t index = world->contacts_used;
  world->contacts_used = index + 1;
  return Element<Contact>(world->contacts.address, index);
}

// --- Contacts ---

// Which object depends on other_groups' top byte.
CollisionObject* ContactObject(const Contact* contact) {
  return (contact->other_groups & 0xFF000000) == 0 ? contact->other.get() : nullptr;
}
CollisionObject* ContactOtherObject(const Contact* contact) {
  return (contact->other_groups & 0xFF000000) != 0 ? contact->other.get() : nullptr;
}

Contact* ContactNext(const Contact* contact, uint32_t groups) {
  for (Contact* next = contact->next; next != nullptr; next = next->next) {
    if (next->other_groups & groups) {
      return next;
    }
  }
  return nullptr;
}

// --- The vehicle ---

// No bounds check.
Vehicle* VehicleGet(uint32_t index) {
  const uint32_t vehicles = *At<u32_be>(kVehicles);
  return vehicles != 0 ? Element<Vehicle>(vehicles, index) : nullptr;
}

float VehicleDistancePerFrame(Guest& g, const Vehicle* vehicle) {
  Scalar(g);
  return vehicle->dynamics.speed * kFrameTime;
}

float VehicleSpeedKmh(const Vehicle* vehicle) { return vehicle->dynamics.speed * 3.6f; }
float VehicleSpeedKmh(Guest& g, const Vehicle* vehicle) {
  Scalar(g);
  return VehicleSpeedKmh(vehicle);
}

RoutePosition* VehicleWheelRoutePosition(Vehicle* vehicle, uint32_t wheel) {
  return Element<RoutePosition>(AddressOf(vehicle->wheel_route_positions), wheel);
}

void VehicleSpeedAndPlace(Guest& g, VehicleSpeedRecord* out, const Vehicle* vehicle) {
  Scalar(g);
  out->speed_kmh = vehicle->dynamics.speed * kKmhPerMs;
  out->section = vehicle->route_position.section;
  out->slice = vehicle->route_position.slice;
}

// Rows' w are left alone. The squared length is the vector unit's: flush to
// zero, its lanes' order.
void QuaternionToMatrix3(Guest& g, Matrix* out, const Vector* q) {
  g.ctx.fpscr.enableFlushMode();
  const simde__m128 lanes = simde_mm_set_ps(q->x, q->y, q->z, q->w);
  const float length_squared = simde_mm_cvtss_f32(simde_mm_dp_ps(lanes, lanes, 0xFF));
  g.ctx.fpscr.disableFlushModeUnconditional();

  const float x = q->x, y = q->y, z = q->z, w = q->w;
  const float s = kTwo / length_squared;
  const float ys = y * s, zs = z * s, xs = x * s;
  const float yy = y * ys, zz = z * zs, xx = x * xs;
  const float wy = w * ys, wx = w * xs, xy = x * ys;
  const float wz = w * zs, xz = x * zs, yz = y * zs;
  out->right.y = xy + wz;
  out->right.z = xz - wy;
  out->forward.x = xz + wy;
  out->up.x = xy - wz;
  out->right.x = kOne - (zz + yy);
  out->up.z = yz + wx;
  out->up.y = kOne - (zz + xx);
  out->forward.y = yz - wx;
  out->forward.z = kOne - (yy + xx);
}

void QuaternionToMatrix(Guest& g, Matrix* out, const Vector* q) {
  QuaternionToMatrix3(g, out, q);
  out->position.z = kZero;
  out->position.y = kZero;
  out->position.x = kZero;
  out->position.w = kOne;
}

// --- Lists ---

// The first node when n is past the end, as the game does.
PoolNode* ListAt(const PoolNodeList* list, int32_t n) {
  PoolNode* first = list->first;
  int32_t index = 0;
  for (PoolNode* node = first; node != nullptr; node = node->next, index++) {
    if (index == n) {
      return node;
    }
  }
  return first;
}

// CollisionWorld::Callback: calls the ground callback with the same registers.
void CollisionWorldCallback(Guest& g) {
  g.CallAddress(game::TheCollisionWorld()->callback);
}

// unknown_381792 the count; copied by the game's memcpy.
void RaceEntriesAdd(Guest& g, RaceEntries* entries, uint32_t from) {
  renderer::Memcpy(g, AddressOf(Element<RaceEntry>(AddressOf(entries->entries), entries->unknown_381792)),
         from, uint32_t(sizeof(RaceEntry)));
  entries->unknown_381792 = entries->unknown_381792 + 1;
}

// -1 the last.
RaceEntry* RaceEntriesAt(RaceEntries* entries, int32_t index) {
  if (index == -1) {
    const int32_t count = int32_t(entries->unknown_381792);
    if (count <= 0) {
      return nullptr;
    }
    return Element<RaceEntry>(AddressOf(entries->entries), uint32_t(count - 1));
  }
  return Element<RaceEntry>(AddressOf(entries->entries), uint32_t(index));
}

void RaceEntryAddPart(RaceEntry* entry, uint32_t a, uint32_t b) {
  Element<game::RaceEntryPart>(AddressOf(entry->parts), entry->unknown_0)->unknown_0 = a;
  Element<game::RaceEntryPart>(AddressOf(entry->parts), entry->unknown_0)->unknown_4 = b;
  entry->unknown_0 = entry->unknown_0 + 1;
}

PoolNodeList* CarSceneList(CarScene* scene, uint32_t index) {
  return Element<PoolNodeList>(AddressOf(scene->pools), index);
}

PoolNodeList* ScenePoolSetList(ScenePoolSet* set, uint32_t pool) {
  return Element<PoolNodeList>(AddressOf(set->lists), pool);
}

// No bounds check.
game::StagePair* StagePairAt(Stage* stage, int32_t n) {
  return Element<game::StagePair>(AddressOf(stage->pairs), uint32_t(n));
}

// unknown_800 the count, unknown_804 the current one.
bool StagesHasNext(const Stages* stages) {
  return int32_t(stages->unknown_804) < int32_t(stages->unknown_800) - 1;
}

// Stages::Copy: the stage (-1 the current one) copied through the game's memcpy, which an
// SBX hook wraps.
void StagesCopy(Guest& g, Stage* out, Stages* stages, int32_t index) {
  renderer::Memcpy(g, AddressOf(out), AddressOf(&stages->StageAt(index)), uint32_t(sizeof(Stage)));
}

}  // namespace game

namespace {

using game::ListAt;

// --- The scene's pools ---

ScenePoolObjectHeader* PoolObject(PoolNode* node) {
  return At<ScenePoolObjectHeader>(AddressOf(node));
}

// For no node the game reads the state from address 16, which is never 3.
bool IsInUse(PoolNode* node) {
  return node != nullptr && PoolObject(node)->state == ScenePoolObjectHeader::kInUse;
}

constexpr uint32_t kSceneModels = 7;


// Marks the first free object in use; its index, or -1.
int32_t ClaimFree(PoolNodeList* list) {
  const int32_t count = int32_t(list->count);
  for (int32_t i = 0; i < count; i++) {
    ScenePoolObjectHeader* object = PoolObject(ListAt(list, i));
    if (object != nullptr && object->state == 0) {
      object->state = ScenePoolObjectHeader::kInUse;
      return i;
    }
  }
  return -1;
}

PoolNode* InUse(PoolNodeList* list, int32_t index) {
  PoolNode* node = ListAt(list, index);
  return IsInUse(node) ? node : nullptr;
}

// The first set's object set-ups, by pool.
PPCFunc* const kPoolSetUps[] = {
    sub_820D5B70,  // Car models.
    sub_820D71C0,  // Car parts.
    sub_820D6498,  // Cockpits.
    sub_820D7660,  // Interiors.
    sub_820D67F8,  // Pool 4's objects.
    sub_820D8DD8,  // Wheels.
    sub_820D86C0,  // Traffic cars.
};

PoolNode* ScenePoolsSetUp(Guest& g, ScenePoolSet* set, uint32_t pool, int32_t index,
                          uint32_t record) {
  PoolNode* node = ListAt(ScenePoolSetList(set, pool), index);
  if (!IsInUse(node)) {
    return nullptr;
  }
  if (pool < std::size(kPoolSetUps)) {
    g.Call(kPoolSetUps[pool], node, record);
  }
  return node;
}

void SceneUpdateModels(Guest& g, CarScene* scene) {
  PoolNodeList* models = CarSceneList(scene, kSceneModels);
  const int32_t count = int32_t(models->count);
  for (int32_t i = 0; i < count; i++) {
    PoolNode* node = ListAt(models, i);
    if (IsInUse(node)) {
      SceneModelUpdate(g, reinterpret_cast<game::SceneModel*>(node));
    }
  }
}

CarSceneItem* SceneFindModel(CarScene* scene, uint32_t type, int32_t nth) {
  PoolNodeList* models = CarSceneList(scene, kSceneModels);
  const int32_t count = int32_t(models->count);
  int32_t found = 0;
  for (int32_t i = 0; i < count; i++) {
    PoolNode* node = ListAt(models, i);
    CarSceneItem* item = At<CarSceneItem>(AddressOf(node));
    if (IsInUse(node) && item->type == type) {
      if (found == nth) {
        return item;
      }
      found++;
    }
  }
  return nullptr;
}

// --- The stages, racers and race entries ---

RaceData* TheRaceData() { return At<RaceData>(*At<u32_be>(game::kRaceData)); }

// -1 the current one; no bounds check.
Stage* StageAt(Stages* stages, int32_t index) {
  const uint32_t i = index == -1 ? uint32_t(stages->unknown_804) : uint32_t(index);
  return Element<Stage>(AddressOf(stages->stages), i);
}



bool StagesHasRacer(Stages* stages, int32_t racer, int32_t index) {
  const Stage* stage = StageAt(stages, index);
  for (const game::StagePair& pair : stage->pairs) {
    if (pair.unknown_0 == -1) {
      return false;
    }
    if (pair.unknown_0 == racer) {
      return true;
    }
  }
  return false;
}




// The pair before the first unused one (first 0xFFFF), or the last. When the
// first is unused, the four bytes before the list.
void PairsLast(Pair* out, const Pair* pairs) {
  const uint32_t at = AddressOf(pairs);
  for (int i = 0; i < kPairs; i++) {
    if (pairs[i].first == 0xFFFF) {
      *out = *Element<Pair>(at, uint32_t(i - 1));
      return;
    }
  }
  *out = pairs[kPairs - 1];
}

void PairsAt(Pair* out, const Pair* pairs, int32_t i) {
  if (i < kPairs) {
    *out = *Element<Pair>(AddressOf(pairs), uint32_t(i));
    return;
  }
  out->first = 0xFFFF;
  out->second = 0xFFFF;
}

}  // namespace

#define SBX_ACCESSORS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// A getter of a member's address: r3 the object; r3 the member.
#define SBX_MEMBER_ADDRESS(address, Type, member)                    \
  extern "C" GUEST_FUNC(sub_##address) {                             \
    SBX_ACCESSORS_FALLBACK(sub_##address)                            \
    ctx.r3.u64 = AddressOf(&At<Type>(ctx.r3.u32)->member);           \
  }

SBX_MEMBER_ADDRESS(82098DE8, RigidBody, force)             // RigidBody::Force
SBX_MEMBER_ADDRESS(820B65A0, Contact, point)               // Contact::Position
SBX_MEMBER_ADDRESS(820B6718, RigidBody, velocity)          // RigidBody::Velocity
SBX_MEMBER_ADDRESS(820B6720, RigidBody, unknown_144)       // RigidBody::Field144
SBX_MEMBER_ADDRESS(820B67C8, RigidBody, orientation)       // RigidBody::Orientation
SBX_MEMBER_ADDRESS(820B67E8, RigidBody, angular_velocity)  // RigidBody::AngularVelocity
SBX_MEMBER_ADDRESS(8236FD40, RigidBody, torque)            // RigidBody::Torque

#undef SBX_MEMBER_ADDRESS

// RigidBody::Matrix: r3 the body; r3 its matrix.
game::Matrix* game::RigidBodyMatrix(RigidBody* body) { return &body->transform; }

extern "C" GUEST_FUNC(sub_820B67D0) {
  SBX_ACCESSORS_FALLBACK(sub_820B67D0)
  ctx.r3.u64 = AddressOf(game::RigidBodyMatrix(At<RigidBody>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_820B6728) {  // RigidBody::Field160
  SBX_ACCESSORS_FALLBACK(sub_820B6728)
  ctx.r3.u64 = AddressOf(game::RigidBodyField160(At<RigidBody>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82249148) {  // RigidBody::Position
  SBX_ACCESSORS_FALLBACK(sub_82249148)
  ctx.r3.u64 = AddressOf(game::RigidBodyPosition(At<RigidBody>(ctx.r3.u32)));
}

// RigidBody::AddForce and AddTorque: r3 the body, r4 the vector added.
extern "C" GUEST_FUNC(sub_820B67F8) {
  SBX_ACCESSORS_FALLBACK(sub_820B67F8)
  AddTo(g, &At<RigidBody>(ctx.r3.u32)->force, At<Vector>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820B6800) {
  SBX_ACCESSORS_FALLBACK(sub_820B6800)
  AddTo(g, &At<RigidBody>(ctx.r3.u32)->torque, At<Vector>(ctx.r4.u32));
}

// CollisionObject::SetWord264: r3 the object, r4 the word. Returns r3.
extern "C" GUEST_FUNC(sub_820B7B60) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B60)
  At<CollisionObject>(ctx.r3.u32)->unknown_264 = ctx.r4.u32;
}

// Collision::SetGlobal78 and SetGlobal7C: r3 the object, made the
// collision world's current one. Returns r3.
extern "C" GUEST_FUNC(sub_820B8600) {
  SBX_ACCESSORS_FALLBACK(sub_820B8600)
  *At<u32_be>(kCollisionCurrentA) = ctx.r3.u32;
}

extern "C" GUEST_FUNC(sub_820B8610) {
  SBX_ACCESSORS_FALLBACK(sub_820B8610)
  *At<u32_be>(kCollisionCurrentB) = ctx.r3.u32;
}

// Stages::SetWord808: r3 the stages, r4 the word. Returns r3.
void game::StagesSetWord808(Stages* stages, uint32_t word) { stages->unknown_808 = word; }

extern "C" GUEST_FUNC(sub_820FFC00) {
  SBX_ACCESSORS_FALLBACK(sub_820FFC00)
  game::StagesSetWord808(At<Stages>(ctx.r3.u32), ctx.r4.u32);
}

// Two debug switches: always on, always off (their argument unused).
bool game::DebugSwitchOn() { return true; }
bool game::DebugSwitchOff() { return false; }

extern "C" GUEST_FUNC(sub_82432A68) {
  SBX_ACCESSORS_FALLBACK(sub_82432A68)
  ctx.r3.u64 = game::DebugSwitchOn() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82433058) {
  SBX_ACCESSORS_FALLBACK(sub_82433058)
  ctx.r3.u64 = game::DebugSwitchOff() ? 1 : 0;
}

// List::Init: r3 the list, made empty. Returns r3.
extern "C" GUEST_FUNC(sub_82579560) {
  SBX_ACCESSORS_FALLBACK(sub_82579560)
  PoolNodeList* list = At<PoolNodeList>(ctx.r3.u32);
  list->first = nullptr;
  list->count = 0;
}

// RigidBody::IsFixed: r3 the body.
extern "C" GUEST_FUNC(sub_820B64D0) {
  SBX_ACCESSORS_FALLBACK(sub_820B64D0)
  ctx.r3.u64 = At<RigidBody>(ctx.r3.u32)->fixed;
}

// CollisionObject::Word264: r3 the object.
extern "C" GUEST_FUNC(sub_820B7B58) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B58)
  ctx.r3.u64 = At<CollisionObject>(ctx.r3.u32)->unknown_264;
}

// Float getters: r3 the object; the value in f1.
#define SBX_FLOAT_GETTER(address, Type, member)                             \
  extern "C" GUEST_FUNC(sub_##address) {                                    \
    SBX_ACCESSORS_FALLBACK(sub_##address)                                   \
    ctx.fpscr.disableFlushMode();                                           \
    ctx.f1.f64 = double(float(At<Type>(ctx.r3.u32)->member));               \
  }

SBX_FLOAT_GETTER(820B94F0, BoxShape, shape.unknown_28)     // BoxShape::Float28
SBX_FLOAT_GETTER(820BFF80, VehicleDynamics, speed)         // Vehicle::Speed

#undef SBX_FLOAT_GETTER

extern "C" GUEST_FUNC(sub_825741C0) {  // RigidBody::Mass
  SBX_ACCESSORS_FALLBACK(sub_825741C0)
  ctx.f1.f64 = double(game::RigidBodyMass(g, At<RigidBody>(ctx.r3.u32)));
}

// Float setters: r3 the object, f1 the value.
#define SBX_FLOAT_SETTER(address, Type, member)                             \
  extern "C" GUEST_FUNC(sub_##address) {                                    \
    SBX_ACCESSORS_FALLBACK(sub_##address)                                   \
    ctx.fpscr.disableFlushMode();                                           \
    At<Type>(ctx.r3.u32)->member = float(ctx.f1.f64);                       \
  }

SBX_FLOAT_SETTER(820A88B0, CollisionObject, torque_scale)  // CollisionObject::SetFloat224
SBX_FLOAT_SETTER(820B67F0, RigidBody, spin_cap)        // RigidBody::SetFloat112
SBX_FLOAT_SETTER(820CC210, BoxShape, shape.unknown_16)    // BoxShape::SetFloat16
SBX_FLOAT_SETTER(820B94E8, BoxShape, shape.unknown_20)    // BoxShape::SetFloat20
SBX_FLOAT_SETTER(820B9500, BoxShape, shape.unknown_24)    // BoxShape::SetFloat24
SBX_FLOAT_SETTER(820B94F8, BoxShape, shape.unknown_28)    // BoxShape::SetFloat28

#undef SBX_FLOAT_SETTER

// A collision object's group bits set or cleared: r3 the object, r4 the
// bits.
#define SBX_SET_BITS(address, member)                                       \
  extern "C" GUEST_FUNC(sub_##address) {                                    \
    SBX_ACCESSORS_FALLBACK(sub_##address)                                   \
    CollisionObject* object = At<CollisionObject>(ctx.r3.u32);              \
    object->member = object->member | ctx.r4.u32;                           \
  }
#define SBX_CLEAR_BITS(address, member)                                     \
  extern "C" GUEST_FUNC(sub_##address) {                                    \
    SBX_ACCESSORS_FALLBACK(sub_##address)                                   \
    CollisionObject* object = At<CollisionObject>(ctx.r3.u32);              \
    object->member = object->member & ~ctx.r4.u32;                          \
  }

SBX_CLEAR_BITS(820B7BB8, unknown_252)    // CollisionObject::ClearBits252
SBX_CLEAR_BITS(820B7BD8, response_groups)

#undef SBX_SET_BITS

extern "C" GUEST_FUNC(sub_820B7BE8) {  // CollisionObject::AddPushOutGroups
  SBX_ACCESSORS_FALLBACK(sub_820B7BE8)
  game::CollisionObjectAddPushOutGroups(At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}
#undef SBX_CLEAR_BITS

// CollisionObject::RemovePushOutGroups: r3 the object, r4 the groups.
void game::CollisionObjectRemovePushOutGroups(CollisionObject* object, uint32_t groups) {
  object->push_out_groups = object->push_out_groups & ~groups;
}

extern "C" GUEST_FUNC(sub_820B7BF8) {
  SBX_ACCESSORS_FALLBACK(sub_820B7BF8)
  game::CollisionObjectRemovePushOutGroups(At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}

// Stages::Word808: r3 the stages.
uint32_t game::StagesWord808(const Stages* stages) { return stages->unknown_808; }

extern "C" GUEST_FUNC(sub_820FFDB8) {
  SBX_ACCESSORS_FALLBACK(sub_820FFDB8)
  ctx.r3.u64 = game::StagesWord808(At<Stages>(ctx.r3.u32));
}

// CollisionObject::SetSize: r3 the object, r4 the size. Returns the size's
// address in the object.
game::Vector* game::CollisionObjectSetSize(CollisionObject* object, const Vector* size) {
  object->size = *size;
  return &object->size;
}

extern "C" GUEST_FUNC(sub_820B7C08) {
  SBX_ACCESSORS_FALLBACK(sub_820B7C08)
  ctx.r3.u64 = AddressOf(game::CollisionObjectSetSize(At<CollisionObject>(ctx.r3.u32),
                                                      At<Vector>(ctx.r4.u32)));
}

// Copies: r4 into r3. Each returns r3.
extern "C" GUEST_FUNC(sub_820B7C10) {  // CollisionRecord::Copy
  SBX_ACCESSORS_FALLBACK(sub_820B7C10)
  *At<CollisionRecord>(ctx.r3.u32) = *At<CollisionRecord>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820FFFE8) {  // Pair::Copy
  SBX_ACCESSORS_FALLBACK(sub_820FFFE8)
  *At<Pair>(ctx.r3.u32) = *At<Pair>(ctx.r4.u32);
}

void game::Vec4Copy(Vector* to, const Vector* from) { *to = *from; }

extern "C" GUEST_FUNC(sub_82291B20) {  // Vector::Copy
  SBX_ACCESSORS_FALLBACK(sub_82291B20)
  game::Vec4Copy(At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// --- The rigid body ---

// RigidBody::SetGravity: r3 the body, r4 the gravity.
extern "C" GUEST_FUNC(sub_820B64D8) {
  SBX_ACCESSORS_FALLBACK(sub_820B64D8)
  game::RigidBodySetGravity(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::SetMass: r3 the body, f1 the mass.
extern "C" GUEST_FUNC(sub_820B6530) {
  SBX_ACCESSORS_FALLBACK(sub_820B6530)
  game::RigidBodySetMass(g, At<RigidBody>(ctx.r3.u32), ctx.f1.f64);
}

// RigidBody::SetCenterOfMass: r3 the body, r4 the offset.
extern "C" GUEST_FUNC(sub_820B6670) {
  SBX_ACCESSORS_FALLBACK(sub_820B6670)
  game::RigidBodySetCenterOfMass(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::MaxSpeed: r3 the body; f1.
extern "C" GUEST_FUNC(sub_820B6740) {
  SBX_ACCESSORS_FALLBACK(sub_820B6740)
  ctx.f1.f64 = double(game::RigidBodyMaxSpeed(g, At<RigidBody>(ctx.r3.u32)));
}

// Vehicle::WheelSlip: r3 the vehicle, r4 the wheel, f1 the threshold (km/h);
// the slip in f1.
extern "C" GUEST_FUNC(sub_820BFFB8) {
  SBX_ACCESSORS_FALLBACK(sub_820BFFB8)
  ctx.f1.f64 = double(game::VehicleWheelSlip(g, At<VehicleDynamics>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64));
}

// Vehicle::MaxWheelSlip: r3 the vehicle, f1 the threshold; the slip in f1.
extern "C" GUEST_FUNC(sub_820C00C8) {
  SBX_ACCESSORS_FALLBACK(sub_820C00C8)
  ctx.f1.f64 = double(game::VehicleMaxWheelSlip(g, At<VehicleDynamics>(ctx.r3.u32), ctx.f1.f64));
}

// RigidBody::PointVelocity: r3 out, r4 the body, r5 the point. Returns out.
extern "C" GUEST_FUNC(sub_820B6760) {
  SBX_ACCESSORS_FALLBACK(sub_820B6760)
  ctx.r3.u64 = AddressOf(game::RigidBodyPointVelocity(
      g, At<Vector>(ctx.r3.u32), At<RigidBody>(ctx.r4.u32), At<Vector>(ctx.r5.u32)));
}

// RigidBody::AddForceAt and AddTorqueAt: r3 the body, r4 the force, r5 the
// point.
extern "C" GUEST_FUNC(sub_820B6808) {
  SBX_ACCESSORS_FALLBACK(sub_820B6808)
  game::RigidBodyAddForceAt(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32),
                            At<Vector>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_820B6878) {
  SBX_ACCESSORS_FALLBACK(sub_820B6878)
  ctx.r3.u64 = game::RigidBodyAddTorqueAt(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32),
                                          At<Vector>(ctx.r5.u32));
}

// --- The collision object, world and contacts ---

// CollisionObject::Link and Unlink: r3 the object, r4 the list's head.
extern "C" GUEST_FUNC(sub_820B7A90) {
  SBX_ACCESSORS_FALLBACK(sub_820B7A90)
  game::CollisionObjectLink(At<CollisionObject>(ctx.r3.u32),
                            At<guest::ptr<CollisionObject>>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820B7AB8) {
  SBX_ACCESSORS_FALLBACK(sub_820B7AB8)
  game::CollisionObjectUnlink(At<CollisionObject>(ctx.r3.u32),
                              At<guest::ptr<CollisionObject>>(ctx.r4.u32));
}

// CollisionObject::FirstContact: r3 the object, r4 the groups.
extern "C" GUEST_FUNC(sub_820B7B30) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B30)
  ctx.r3.u64 = AddressOf(game::CollisionObjectFirstContact(At<CollisionObject>(ctx.r3.u32),
                                                           ctx.r4.u32));
}

// CollisionObject::AddGroups and RemoveGroups: r3 the object, r4 the groups.
extern "C" GUEST_FUNC(sub_820B7B68) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B68)
  game::CollisionObjectAddGroups(g, At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820B7B90) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B90)
  game::CollisionObjectRemoveGroups(g, At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}

// CollisionWorld::SetCallback: r3 the ground callback.
extern "C" GUEST_FUNC(sub_820B8620) {
  SBX_ACCESSORS_FALLBACK(sub_820B8620)
  game::TheCollisionWorld()->callback = ctx.r3.u32;
}

// CollisionWorld::Callback
extern "C" GUEST_FUNC(sub_820B8630) {
  SBX_ACCESSORS_FALLBACK(sub_820B8630)
  game::CollisionWorldCallback(g);
}

// CollisionWorld::NewContact: the pool's next contact, or 0.
extern "C" GUEST_FUNC(sub_820B88E0) {
  SBX_ACCESSORS_FALLBACK(sub_820B88E0)
  ctx.r3.u64 = AddressOf(game::CollisionWorldNewContact());
}

// The hit records' count, hits and merged hits.
extern "C" GUEST_FUNC(sub_820B8B28) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B28)
  ctx.r3.u64 = game::TheCollisionWorld()->query_capacity;
}

extern "C" GUEST_FUNC(sub_820B8B38) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B38)
  ctx.r3.u64 = game::TheCollisionWorld()->hits.address;
}

extern "C" GUEST_FUNC(sub_820B8B48) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B48)
  ctx.r3.u64 = game::TheCollisionWorld()->merged_hits.address;
}

// Contact::Object and OtherObject: r3 the contact.
extern "C" GUEST_FUNC(sub_820B8B58) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B58)
  ctx.r3.u64 = AddressOf(game::ContactObject(At<Contact>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_820B8B78) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B78)
  ctx.r3.u64 = AddressOf(game::ContactOtherObject(At<Contact>(ctx.r3.u32)));
}

// Contact::Next: r3 the contact, r4 the groups.
extern "C" GUEST_FUNC(sub_820B8BA0) {
  SBX_ACCESSORS_FALLBACK(sub_820B8BA0)
  ctx.r3.u64 = AddressOf(game::ContactNext(At<Contact>(ctx.r3.u32), ctx.r4.u32));
}

// --- The vehicle ---

// Vehicle::Get: r3 the index.
extern "C" GUEST_FUNC(sub_820C0288) {
  SBX_ACCESSORS_FALLBACK(sub_820C0288)
  ctx.r3.u64 = AddressOf(game::VehicleGet(ctx.r3.u32));
}

// Vehicle::GetDistancePerFrame: r3 the vehicle; f1.
extern "C" GUEST_FUNC(sub_820BFF88) {
  SBX_ACCESSORS_FALLBACK(sub_820BFF88)
  ctx.f1.f64 = double(game::VehicleDistancePerFrame(g, At<Vehicle>(ctx.r3.u32)));
}

// Vehicle::GetSpeedKmh: r3 the vehicle; f1.
extern "C" GUEST_FUNC(sub_820BFF60) {
  SBX_ACCESSORS_FALLBACK(sub_820BFF60)
  ctx.f1.f64 = double(game::VehicleSpeedKmh(g, At<Vehicle>(ctx.r3.u32)));
}

// Two empty functions; nothing in the image refers to them.
extern "C" GUEST_FUNC(sub_820B7B8C) {
  SBX_ACCESSORS_FALLBACK(sub_820B7B8C)
}

extern "C" GUEST_FUNC(sub_820B7BB4) {
  SBX_ACCESSORS_FALLBACK(sub_820B7BB4)
}

// Vehicle::WheelContact: r3 the vehicle, r4 the wheel; its route position.
extern "C" GUEST_FUNC(sub_820BFFA8) {
  SBX_ACCESSORS_FALLBACK(sub_820BFFA8)
  ctx.r3.u64 = AddressOf(game::VehicleWheelRoutePosition(At<Vehicle>(ctx.r3.u32), ctx.r4.u32));
}

// Vehicle::SpeedAndPlace: r3 out, r4 the vehicle.
extern "C" GUEST_FUNC(sub_820C03B0) {
  SBX_ACCESSORS_FALLBACK(sub_820C03B0)
  game::VehicleSpeedAndPlace(g, At<game::VehicleSpeedRecord>(ctx.r3.u32),
                             At<Vehicle>(ctx.r4.u32));
}

// Quaternion::ToMatrix3 and ToMatrix: r3 out, r4 the quaternion. Return out.
extern "C" GUEST_FUNC(sub_820C02B0) {
  SBX_ACCESSORS_FALLBACK(sub_820C02B0)
  game::QuaternionToMatrix3(g, At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820C0370) {
  SBX_ACCESSORS_FALLBACK(sub_820C0370)
  game::QuaternionToMatrix(g, At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Car::GetSpecSheet: r3 the car; its working copy of its spec's block 2,
// or 0.
game::SpecBlock2* game::CarSpecSheet(Car* car) { return car != nullptr ? &car->setup.block2 : nullptr; }

extern "C" GUEST_FUNC(sub_820C4360) {
  SBX_ACCESSORS_FALLBACK(sub_820C4360)
  ctx.r3.u64 = AddressOf(game::CarSpecSheet(At<Car>(ctx.r3.u32)));
}

// --- Lists and the scene's pools ---

// List::At: r3 the list, r4 n.
extern "C" GUEST_FUNC(sub_82579570) {
  SBX_ACCESSORS_FALLBACK(sub_82579570)
  ctx.r3.u64 = AddressOf(ListAt(At<PoolNodeList>(ctx.r3.u32), ctx.r4.s32));
}

namespace game {

void CarSceneUpdateModels(Guest& g, CarScene* scene) { SceneUpdateModels(g, scene); }
CarSceneItem* CarSceneFindModel(CarScene* scene, uint32_t type, int32_t nth) {
  return SceneFindModel(scene, type, nth);
}

// ScenePools::ClaimB: marks the pool's first free object in use; its index, or -1.
int32_t CarScenePoolClaim(CarScene* scene, uint32_t pool) { return ClaimFree(CarSceneList(scene, pool)); }

// ScenePools::GetB: the object if it's in use, else null.
PoolNode* CarScenePoolObject(CarScene* scene, uint32_t pool, int32_t index) {
  return InUse(CarSceneList(scene, pool), index);
}

int32_t ScenePoolSetClaim(ScenePoolSet* set, uint32_t pool) {
  return ClaimFree(ScenePoolSetList(set, pool));
}
PoolNode* ScenePoolSetObject(ScenePoolSet* set, uint32_t pool, int32_t index) {
  return InUse(ScenePoolSetList(set, pool), index);
}
PoolNode* ScenePoolSetSetUp(Guest& g, ScenePoolSet* set, uint32_t pool, int32_t index,
                            uint32_t record) {
  return ScenePoolsSetUp(g, set, pool, index, record);
}

Vector* RigidBodyField160(RigidBody* body) { return &body->unknown_160; }

Vector* RigidBodyPosition(RigidBody* body) { return &body->position; }

float RigidBodyMass(Guest& g, const RigidBody* body) {
  g.ctx.fpscr.disableFlushMode();
  return float(body->mass);
}

void CollisionObjectAddPushOutGroups(CollisionObject* object, uint32_t groups) {
  object->push_out_groups = object->push_out_groups | groups;
}

}  // namespace game

// ScenePools::ClaimA and ClaimB: r3 the pool set or car scene, r4 the pool.
// The object's index, or -1.
extern "C" GUEST_FUNC(sub_820C40D8) {
  SBX_ACCESSORS_FALLBACK(sub_820C40D8)
  ctx.r3.s64 = ClaimFree(ScenePoolSetList(At<ScenePoolSet>(ctx.r3.u32), ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820C5868) {
  SBX_ACCESSORS_FALLBACK(sub_820C5868)
  ctx.r3.s64 = game::CarScenePoolClaim(At<CarScene>(ctx.r3.u32), ctx.r4.u32);
}

// ScenePools::GetA and GetB: r3 the pool set or car scene, r4 the pool, r5
// the index. The object if it's in use, else 0.
extern "C" GUEST_FUNC(sub_820C4230) {
  SBX_ACCESSORS_FALLBACK(sub_820C4230)
  ctx.r3.u64 = AddressOf(InUse(ScenePoolSetList(At<ScenePoolSet>(ctx.r3.u32), ctx.r4.u32), ctx.r5.s32));
}

extern "C" GUEST_FUNC(sub_820C59D8) {
  SBX_ACCESSORS_FALLBACK(sub_820C59D8)
  ctx.r3.u64 = AddressOf(game::CarScenePoolObject(At<CarScene>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32));
}

// ScenePools::SetUp: r3 the pool set, r4 the pool, r5 the index, r6 the
// set-up record. The object, or 0 when it isn't in use.
extern "C" GUEST_FUNC(sub_820C4148) {
  SBX_ACCESSORS_FALLBACK(sub_820C4148)
  ctx.r3.u64 = AddressOf(ScenePoolsSetUp(g, At<ScenePoolSet>(ctx.r3.u32), ctx.r4.u32,
                                         ctx.r5.s32, ctx.r6.u32));
}

// CarScene::UpdateModels: r3 the car scene.
extern "C" GUEST_FUNC(sub_820C5818) {
  SBX_ACCESSORS_FALLBACK(sub_820C5818)
  SceneUpdateModels(g, At<CarScene>(ctx.r3.u32));
}

// ScenePools::FindModel: r3 the car scene, r4 the type, r5 which of them.
extern "C" GUEST_FUNC(sub_820C5B28) {
  SBX_ACCESSORS_FALLBACK(sub_820C5B28)
  ctx.r3.u64 = AddressOf(game::CarSceneFindModel(At<CarScene>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32));
}

// --- The race data, stages, racers and race entries ---

// RaceData::SetWord59618, SetWord5961C (unless 0) and SetWord32: r3 the
// word.
void game::RaceDataSetWord59618(uint32_t word) {
  if (word != 0) {
    TheRaceData()->racers.unknown_444768[2] = word;
  }
}

void game::RaceDataSetWord5961C(uint32_t word) {
  if (word != 0) {
    TheRaceData()->racers.unknown_444768[3] = word;
  }
}

void game::RaceDataSetCourseVariant(int32_t variant) { TheRaceData()->course_variant = variant; }

extern "C" GUEST_FUNC(sub_820FFA68) {
  SBX_ACCESSORS_FALLBACK(sub_820FFA68)
  game::RaceDataSetWord59618(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820FFA88) {
  SBX_ACCESSORS_FALLBACK(sub_820FFA88)
  game::RaceDataSetWord5961C(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820FFAB8) {
  SBX_ACCESSORS_FALLBACK(sub_820FFAB8)
  game::RaceDataSetCourseVariant(ctx.r3.s32);
}

// Racers::IndexOf: r3 the racers, r4 the id.
extern "C" GUEST_FUNC(sub_820FFB48) {
  SBX_ACCESSORS_FALLBACK(sub_820FFB48)
  ctx.r3.s64 = At<Racers>(ctx.r3.u32)->IndexOf(ctx.r4.s32);
}

// Stages::HasNext: r3 the stages.
extern "C" GUEST_FUNC(sub_820FFB80) {
  SBX_ACCESSORS_FALLBACK(sub_820FFB80)
  ctx.r3.u64 = StagesHasNext(At<Stages>(ctx.r3.u32)) ? 1 : 0;
}

// Stages::SetType: r3 the stages, r4 the type, r5 the stage (-1 a new one).
extern "C" GUEST_FUNC(sub_820FFBA0) {
  SBX_ACCESSORS_FALLBACK(sub_820FFBA0)
  At<Stages>(ctx.r3.u32)->SetType(ctx.r4.s32, ctx.r5.s32);
}

// A stage's words: r3 the stages, r4 the stage (-1 the current one).
uint32_t game::StagesType(Stages* stages,
                          int32_t index) { return StageAt(stages, index)->unknown_0; }

extern "C" GUEST_FUNC(sub_820FFD38) {  // Stages::Type
  SBX_ACCESSORS_FALLBACK(sub_820FFD38)
  ctx.r3.u64 = game::StagesType(At<Stages>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_820FFD58) {  // Stages::Word4
  SBX_ACCESSORS_FALLBACK(sub_820FFD58)
  ctx.r3.u64 = StageAt(At<Stages>(ctx.r3.u32), ctx.r4.s32)->unknown_4;
}

extern "C" GUEST_FUNC(sub_820FFD80) {  // Stages::IsType2Or3
  SBX_ACCESSORS_FALLBACK(sub_820FFD80)
  const uint32_t type = StageAt(At<Stages>(ctx.r3.u32), ctx.r4.s32)->unknown_0;
  ctx.r3.u64 = type == 2 || type == 3 ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820FFDC0) {  // Stages::Word76
  SBX_ACCESSORS_FALLBACK(sub_820FFDC0)
  ctx.r3.u64 = StageAt(At<Stages>(ctx.r3.u32), ctx.r4.s32)->unknown_76;
}

// A stage's racer pair's words: r3 the stages, r4 the pair, r5 the stage.
extern "C" GUEST_FUNC(sub_820FFDE8) {  // Stages::Racer
  SBX_ACCESSORS_FALLBACK(sub_820FFDE8)
  Stage* stage = StageAt(At<Stages>(ctx.r3.u32), ctx.r5.s32);
  ctx.r3.u64 = uint32_t(int32_t(StagePairAt(stage, ctx.r4.s32)->unknown_0));
}

extern "C" GUEST_FUNC(sub_820FFE18) {  // Stages::RacerWord
  SBX_ACCESSORS_FALLBACK(sub_820FFE18)
  Stage* stage = StageAt(At<Stages>(ctx.r3.u32), ctx.r5.s32);
  ctx.r3.u64 = StagePairAt(stage, ctx.r4.s32)->unknown_4;
}

// Stages::HasRacer: r3 the stages, r4 the racer's id, r5 the stage.
extern "C" GUEST_FUNC(sub_820FFE48) {
  SBX_ACCESSORS_FALLBACK(sub_820FFE48)
  ctx.r3.u64 = StagesHasRacer(At<Stages>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32) ? 1 : 0;
}

// Stages::Words24: r3 out, r4 the stages, r5 the stage.
extern "C" GUEST_FUNC(sub_820FFE98) {
  SBX_ACCESSORS_FALLBACK(sub_820FFE98)
  const Stage* stage = StageAt(At<Stages>(ctx.r4.u32), ctx.r5.s32);
  u32_be words[4];
  for (int i = 0; i < 4; i++) {
    words[i] = stage->unknown_24[i];
  }
  u32_be* out = At<u32_be>(ctx.r3.u32);
  for (int i = 0; i < 4; i++) {
    out[i] = words[i];
  }
}

// Stages::Copy: r3 out, r4 the stages, r5 the stage. Returns out.
extern "C" GUEST_FUNC(sub_820FFED8) {
  SBX_ACCESSORS_FALLBACK(sub_820FFED8)
  const uint32_t out = ctx.r3.u32;
  game::StagesCopy(g, At<Stage>(out), At<Stages>(ctx.r4.u32), ctx.r5.s32);
  ctx.r3.u64 = out;
}

// RaceEntry::AddPart: r3 the entry, r4 and r5 the part's words.
extern "C" GUEST_FUNC(sub_820FFF28) {
  SBX_ACCESSORS_FALLBACK(sub_820FFF28)
  RaceEntryAddPart(At<RaceEntry>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// RaceEntries::Add: r3 the entries, r4 the entry copied.
extern "C" GUEST_FUNC(sub_820FFF58) {
  SBX_ACCESSORS_FALLBACK(sub_820FFF58)
  RaceEntriesAdd(g, At<RaceEntries>(ctx.r3.u32), ctx.r4.u32);
}

// RaceEntries::At: r3 the entries, r4 the index (-1 the last).
extern "C" GUEST_FUNC(sub_820FFFA8) {
  SBX_ACCESSORS_FALLBACK(sub_820FFFA8)
  ctx.r3.u64 = AddressOf(RaceEntriesAt(At<RaceEntries>(ctx.r3.u32), ctx.r4.s32));
}

// Pairs::Last and At: r3 out, r4 the five pairs (r5 the index).
void game::RoutePlacesLast(track_route::Place* out, const track_route::Place* places) {
  PairsLast(At<Pair>(AddressOf(out)), At<Pair>(AddressOf(places)));
}

extern "C" GUEST_FUNC(sub_82100000) {
  SBX_ACCESSORS_FALLBACK(sub_82100000)
  game::RoutePlacesLast(At<game::track_route::Place>(ctx.r3.u32),
                        At<game::track_route::Place>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82100060) {
  SBX_ACCESSORS_FALLBACK(sub_82100060)
  PairsAt(At<Pair>(ctx.r3.u32), At<Pair>(ctx.r4.u32), ctx.r5.s32);
}

// SaveData::Of: r3 the player.
extern "C" GUEST_FUNC(sub_82105790) {
  SBX_ACCESSORS_FALLBACK(sub_82105790)
  ctx.r3.u64 = AddressOf(game::SaveDataOf(ctx.r3.u32));
}

// The accessors native code calls by name.

// RigidBody::Field80
Vector* game::RigidBodyRotation(RigidBody* body) { return &body->rotation; }

extern "C" GUEST_FUNC(sub_820B6710) {
  SBX_ACCESSORS_FALLBACK(sub_820B6710)
  ctx.r3.u64 = AddressOf(game::RigidBodyRotation(At<RigidBody>(ctx.r3.u32)));
}

// Vehicle::Identity
RoutePosition* game::VehicleRoutePosition(Vehicle* vehicle) { return &vehicle->route_position; }

extern "C" GUEST_FUNC(sub_820BFFA0) {
  SBX_ACCESSORS_FALLBACK(sub_820BFFA0)
  ctx.r3.u64 = AddressOf(game::VehicleRoutePosition(At<Vehicle>(ctx.r3.u32)));
}

// Contact::Strength (f1)
double game::GetContactStrength(Guest& g, const Contact* contact) {
  g.ctx.fpscr.disableFlushMode();
  return double(float(contact->strength));
}

extern "C" GUEST_FUNC(sub_820B8B98) {
  SBX_ACCESSORS_FALLBACK(sub_820B8B98)
  ctx.f1.f64 = game::GetContactStrength(g, At<Contact>(ctx.r3.u32));
}

// Vehicle::Float2224 (the revs, f1)
double game::VehicleRevs(Guest& g, const Vehicle* vehicle) {
  g.ctx.fpscr.disableFlushMode();
  return double(float(vehicle->dynamics.unknown_2224));
}

extern "C" GUEST_FUNC(sub_820BFF78) {
  SBX_ACCESSORS_FALLBACK(sub_820BFF78)
  ctx.f1.f64 = game::VehicleRevs(g, At<Vehicle>(ctx.r3.u32));
}

// CollisionObject::AddResponseGroups
void game::AddResponseGroups(CollisionObject* object, uint32_t groups) {
  object->response_groups = object->response_groups | groups;
}

extern "C" GUEST_FUNC(sub_820B7BC8) {
  SBX_ACCESSORS_FALLBACK(sub_820B7BC8)
  game::AddResponseGroups(At<CollisionObject>(ctx.r3.u32), ctx.r4.u32);
}
