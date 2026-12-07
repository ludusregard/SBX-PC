// Native rigid body (--native_car_physics, game/physics.h). The matrix and
// quaternion math, memset and the other files' setters stay recompiled or go
// through their overrides. Float steps keep the original's order and fused
// rounding, and the library's temporaries sit in a guest frame laid out as the
// original's, so replays play back the same.

#include "base/settings.h"
#include "game/math.h"
#include "game/physics.h"

#include <cmath>

SBX_SETTING_DECLARE(bool, native_car_physics);

namespace {

using game::Matrix;
using game::RigidBody;
using game::Vector;
using guest::At;
using guest::f32_be;
using guest::Guest;

// Off while CollisionPair::Solve runs the recompiled solver (InRecompiledSolve),
// so the stack the original reads is the game's.
bool On() { return !game::InRecompiledSolve() && SBX_GET(native_car_physics); }

constexpr float kNoCap = 3.4028234663852886e+38f;  // Speed and spin caps after a reset.
constexpr float kGravity = -9.8f;                  // m/s^2
constexpr float kResetInertia = 0.4f;              // Per axis, after a reset.
// The identity quaternion, in the game's writable data.
constexpr uint32_t kIdentityQuaternion = 0x82628100;

// Flush-to-zero off, as the original sets it before each scalar float step.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// Guest stack space for the vector library's temporaries, from +80 of a frame
// of the original's size.
template <typename T, uint32_t kFrameSize>
class GuestFrame {
  static_assert(80 + sizeof(T) <= kFrameSize);

 public:
  explicit GuestFrame(Guest& g) : frame_(g.ctx, kFrameSize), locals_(At<T>(frame_.Local(80))) {}
  T* operator->() const { return locals_; }

 private:
  guest::StackFrame frame_;
  T* locals_;
};

// --- Vector library: each returns the vector it wrote (r3) ---

const Vector* Copy(Guest& g, Vector* to, const Vector* from) {
  const Vector* result = At<Vector>(g.Call(sub_82291B20, to, from));
  Scalar(g);
  return result;
}
const Vector* CopyZero(Guest& g, Vector* to) { return Copy(g, to, At<Vector>(game::kZeroVector)); }
void Add(Guest& g, Vector* v, const Vector* offset) {
  Scalar(g);
  game::vec::AddTo(*v, *offset);
}
void ScaleBy(Guest& g, Vector* v, double by) {
  Scalar(g);
  game::vec::ScaleBy(*v, by);
}
const Vector* Scaled(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::Scaled(*out, *v, by);
  return out;
}
// The library's other scale (w 0.0, v in r5).
const Vector* ScaledDirection(Guest& g, Vector* out, const Vector* v, double by) {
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
// The library's dot under its other name.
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
double Sqrt(Guest& g, double v) {
  Scalar(g);
  return double(game::vec::Sqrt(v));  // sqrtf
}

void SetIdentity(Guest& g, Matrix* matrix) {
  g.Call(sub_82291120, matrix);
  Scalar(g);
}
void SetTranslation(Guest& g, Matrix* matrix, const Vector* v) {
  Scalar(g);
  game::vec::SetTranslation(*matrix, *v);
}
const Vector* Rotate(Guest& g, Vector* out, const Matrix* matrix, const Vector* v) {
  Scalar(g);
  game::vec::Rotate(*out, *matrix, *v);
  return out;
}
const Vector* InverseRotate(Guest& g, Vector* out, const Matrix* matrix, const Vector* v) {
  const Vector* result = At<Vector>(g.Call(sub_822913D8, out, matrix, v));
  Scalar(g);
  return result;
}
void Multiply(Guest& g, Matrix* out, const Matrix* a, const Matrix* b) {
  g.Call(sub_822913C8, out, a, b);
  Scalar(g);
}
void FromQuaternion(Guest& g, Matrix* matrix, const Vector* rotation) {
  g.Call(sub_82291130, matrix, rotation);
  Scalar(g);
}
const Vector* QuaternionFromAxisAngle(Guest& g, Vector* out, const Vector* axis, double angle) {
  g.ctx.f1.f64 = angle;
  const Vector* result = At<Vector>(g.Call(sub_822918A8, out, axis));
  Scalar(g);
  return result;
}
const Vector* QuaternionMultiply(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  const Vector* result = At<Vector>(g.Call(sub_822917B8, out, a, b));
  Scalar(g);
  return result;
}

// Rigid body accessors and setters in other files.
const Vector* PointVelocity(Guest& g, Vector* out, RigidBody* body, const Vector* point) {
  const Vector* result = At<Vector>(g.Call(sub_820B6760, out, body, point));
  Scalar(g);
  return result;
}
void SetMass(Guest& g, RigidBody* body, double mass) {
  g.ctx.f1.f64 = mass;
  g.Call(sub_820B6530, body);
  Scalar(g);
}
void SetGravity(Guest& g, RigidBody* body, const Vector* gravity) {
  g.Call(sub_820B64D8, body, gravity);
  Scalar(g);
}
void SetCenterOfMass(Guest& g, RigidBody* body, const Vector* offset) {
  g.Call(sub_820B6670, body, offset);
  Scalar(g);
}
void SetVelocity(Guest& g, RigidBody* body, const Vector* velocity) {
  g.Call(sub_820B70D8, body, velocity);
  Scalar(g);
}
void SetInertia(Guest& g, RigidBody* body, const Vector* inertia) {
  g.Call(sub_820B7120, body, inertia);
  Scalar(g);
}
void SetOrientation(Guest& g, RigidBody* body, const Vector* rotation) {
  g.Call(sub_820B7088, body, rotation);
  Scalar(g);
}

// Rounded once from the double result, as the game's fnmsubs.
float OneMinus(double a, double b) { return -float(std::fma(a, b, -1.0)); }

bool IsFixed(const RigidBody* body) { return body->fixed != 0; }

}  // namespace

// --- The rigid body ---

// RigidBody::UpdateOrigin: +16 the center of mass, +192 its offset from the
// origin.
void game::RigidBodyUpdateOrigin(Guest& g, RigidBody* body) {
  struct Locals {
    Vector center, origin, turned, difference;
  };
  GuestFrame<Locals, 176> t(g);
  Scalar(g);
  const Vector& center = body->orientation.position;
  t->center = Vector{center.x, center.y, center.z, 0.0f};
  Copy(g, &body->unknown_16, &t->center);
  Rotate(g, &t->turned, &body->orientation, &body->unknown_192);
  Copy(g, &body->position, Difference(g, &t->difference, &body->unknown_16, &t->turned));
  t->origin = Vector{body->position.x, body->position.y, body->position.z, 1.0f};
  Copy(g, &body->transform.position, &t->origin);
}

// RigidBody::UpdateOrientation: also the world inverse inertia, R diag(I^-1) R^T.
void game::RigidBodyUpdateOrientation(Guest& g, RigidBody* body) {
  struct Locals {
    Matrix rows, inverse_inertia, transposed;
  };
  GuestFrame<Locals, 320> t(g);
  SetIdentity(g, &t->rows);
  SetIdentity(g, &t->transposed);
  SetIdentity(g, &t->inverse_inertia);
  FromQuaternion(g, &body->orientation, &body->rotation);
  Copy(g, &body->transform.right, &body->orientation.right);
  Copy(g, &body->transform.up, &body->orientation.up);
  Copy(g, &body->transform.forward, &body->orientation.forward);

  const Matrix& r = body->orientation;
  const Vector& inverse = body->inverse_inertia;
  t->rows = Matrix{{r.right.x, r.right.y, r.right.z, 0.0f},
                   {r.up.x, r.up.y, r.up.z, 0.0f},
                   {r.forward.x, r.forward.y, r.forward.z, 0.0f},
                   {0.0f, 0.0f, 0.0f, 1.0f}};
  t->inverse_inertia = Matrix{{inverse.x, 0.0f, 0.0f, 0.0f},
                              {0.0f, inverse.y, 0.0f, 0.0f},
                              {0.0f, 0.0f, inverse.z, 0.0f},
                              {0.0f, 0.0f, 0.0f, 1.0f}};
  t->transposed = Matrix{{r.right.x, r.up.x, r.forward.x, 0.0f},
                         {r.right.y, r.up.y, r.forward.y, 0.0f},
                         {r.right.z, r.up.z, r.forward.z, 0.0f},
                         {0.0f, 0.0f, 0.0f, 1.0f}};
  Multiply(g, &body->world_inverse_inertia, &t->rows, &t->inverse_inertia);
  Multiply(g, &body->world_inverse_inertia, &body->world_inverse_inertia, &t->transposed);
}

// RigidBody::UpdateVelocity: +160 the speed, +144 the direction ((1, 0, 0) at
// rest), +48 the speed cap.
void game::RigidBodyUpdateVelocity(Guest& g, RigidBody* body) {
  struct Locals {
    Vector along_x, scaled;
  };
  GuestFrame<Locals, 160> t(g);
  Copy(g, &body->velocity, Scaled(g, &t->scaled, &body->momentum, body->inverse_mass));
  const double speed = Length(g, &body->velocity);
  body->unknown_160.x = float(speed);
  const Vector* direction;
  if (speed == 0.0) {
    t->along_x = Vector{1.0f, 0.0f, 0.0f, 0.0f};
    direction = &t->along_x;
  } else {
    direction = Scaled(g, &t->scaled, &body->velocity, double(float(1.0 / speed)));
  }
  Copy(g, &body->unknown_144, direction);

  const float cap = body->unknown_48;
  if (body->unknown_160.x > cap) {
    Copy(g, &body->velocity, ScaledDirection(g, &t->scaled, &body->unknown_144, cap));
    Copy(g, &body->momentum, Scaled(g, &t->scaled, &body->velocity, body->mass));
    body->unknown_160.x = body->unknown_48;
  }
}

// RigidBody::UpdateAngularVelocity: +400 the angular momentum.
void game::RigidBodyUpdateAngularVelocity(Guest& g, RigidBody* body) {
  struct Locals {
    Vector turned;
  };
  GuestFrame<Locals, 144> t(g);
  Rotate(g, &t->turned, &body->world_inverse_inertia, &body->unknown_400);
  Copy(g, &body->angular_velocity, &t->turned);
  const double spin_squared = LengthSquared(g, &body->angular_velocity);
  if (spin_squared > double(body->spin_cap * body->spin_cap)) {
    const double spin = Sqrt(g, spin_squared);
    const float scale = float(double(body->spin_cap) / spin);
    ScaleBy(g, &body->unknown_400, scale);
    ScaleBy(g, &body->angular_velocity, scale);
  }
}

// RigidBody::SetPosition
void game::RigidBodySetPosition(Guest& g, RigidBody* body, const Vector* position) {
  struct Locals {
    Vector origin, center, turned_copy, turned;
  };
  GuestFrame<Locals, 192> t(g);
  Scalar(g);
  SetTranslation(g, &body->transform, position);
  const Vector& placed = body->transform.position;
  t->origin = Vector{placed.x, placed.y, placed.z, 0.0f};
  Copy(g, &body->position, &t->origin);
  Copy(g, &t->turned_copy, Rotate(g, &t->turned, &body->orientation, &body->unknown_192));
  SetTranslation(g, &body->orientation, Sum(g, &t->turned, position, &t->turned_copy));
  const Vector& center = body->orientation.position;
  t->center = Vector{center.x, center.y, center.z, 0.0f};
  Copy(g, &body->unknown_16, &t->center);
}

// RigidBody::EffectiveMassAt: per world axis e, 1 / ((e / m + ((r x e) I^-1) x r) . e).
void game::RigidBodyEffectiveMassAt(Guest& g, RigidBody* body, f32_be out[3],
                                    const Vector* point) {
  struct Locals {
    Vector arm_y;       // +80
    Vector arm_x;       // +96
    Vector arm_z;       // +112
    Vector axis_y;      // +128
    Vector axis_z;      // +144
    Vector r;           // +160
    Vector axis_x;      // +176
    Vector linear_a;    // +192
    Vector linear_b;    // +208
    Vector angular;     // +224
  };
  GuestFrame<Locals, 272> t(g);
  Scalar(g);
  t->axis_x = Vector{1.0f, 0.0f, 0.0f, 0.0f};
  t->axis_y = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  t->axis_z = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  Difference(g, &t->r, point, &body->unknown_16);

  // Each axis with its own temporaries, as the original.
  struct Axis {
    const Vector* e;
    Vector* scaled;  // e / m
    Vector* arm;     // r x e, then its turn
    Vector* sum;
  };
  const Axis axes[3] = {{&t->axis_x, &t->linear_a, &t->arm_x, &t->linear_b},
                        {&t->axis_y, &t->linear_b, &t->arm_y, &t->linear_a},
                        {&t->axis_z, &t->linear_b, &t->arm_z, &t->linear_a}};
  for (int i = 0; i < 3; i++) {
    const Axis& axis = axes[i];
    Scaled(g, axis.scaled, axis.e, body->inverse_mass);
    Cross(g, axis.arm, &t->r, axis.e);
    axis.arm->x = axis.arm->x * body->inverse_inertia.x;
    axis.arm->y = axis.arm->y * body->inverse_inertia.y;
    axis.arm->z = axis.arm->z * body->inverse_inertia.z;
    Copy(g, axis.arm, Cross(g, &t->angular, axis.arm, &t->r));
    Sum(g, axis.sum, axis.scaled, axis.arm);
    out[i] = float(1.0 / Dot(g, axis.sum, axis.e));
  }
}

// RigidBody::ContactImpulse: 0.0 when the point is moving away.
float game::RigidBodyContactImpulse(Guest& g, RigidBody* body, const Vector* point,
                                    const Vector* normal) {
  struct Locals {
    Vector arm;        // +80
    Vector r;          // +96
    Vector velocity;   // +112
    Vector angular;    // +128
    Vector turned;     // +144
  };
  GuestFrame<Locals, 208> t(g);
  PointVelocity(g, &t->velocity, body, point);
  const double closing = -Dot(g, &t->velocity, normal);
  if (closing < 0.0) {
    return 0.0f;
  }
  Difference(g, &t->r, point, &body->unknown_16);
  Cross(g, &t->arm, &t->r, normal);
  Copy(g, &t->arm, Rotate(g, &t->turned, &body->world_inverse_inertia, &t->arm));
  Cross(g, &t->angular, &t->arm, &t->r);
  const double angular = Dot(g, &t->angular, normal);
  const float effective_mass = 1.0f / float(double(body->inverse_mass) + angular);
  body->effective_mass = effective_mass;
  return float(double(effective_mass) * closing);
}

// RigidBody::FrictionImpulse: capped at friction x the normal impulse.
const Vector* game::RigidBodyFrictionImpulse(Guest& g, Vector* out, RigidBody* body,
                                             const Vector* point, const Vector* normal,
                                             double friction, double normal_impulse) {
  struct Locals {
    Vector sliding;   // +80
    Vector velocity;  // +96
    Vector crossed;   // +112
  };
  GuestFrame<Locals, 192> t(g);
  PointVelocity(g, &t->velocity, body, point);
  if (LengthSquared(g, &t->velocity) == 0.0) {
    *out = *At<Vector>(game::kZeroVector);
    return out;
  }
  Cross(g, &t->sliding, normal, &t->velocity);
  Copy(g, &t->sliding, Cross(g, &t->crossed, normal, &t->sliding));
  if (!(LengthSquared(g, &t->sliding) > double(0.01f))) {
    *out = *At<Vector>(game::kZeroVector);
    return out;
  }
  Normalize(g, &t->sliding);
  double limit = double(float(friction * normal_impulse));
  const double stopping = RigidBodyContactImpulse(g, body, point, &t->sliding);
  if (limit > stopping) {
    limit = stopping;
  }
  Scaled(g, out, &t->sliding, limit);
  return out;
}

// With a fixed body the original reads its angular term from stack memory it
// never wrote, so that case stays recompiled.
bool game::RigidBodyContactImpulseWithIsNative(const RigidBody* a, const RigidBody* b) {
  return a->fixed != 1 && b->fixed != 1;
}

// RigidBody::ContactImpulseWith: 0.0 when the bodies are parting. Neither body
// may be fixed.
float game::RigidBodyContactImpulseWith(Guest& g, RigidBody* a, const Vector* point,
                                        const Vector* normal, RigidBody* b) {
  struct Locals {
    Vector angular_a;    // +80
    Vector angular_b;    // +96
    Vector r;            // +112
    Vector velocity_b;   // +128
    Vector velocity_a;   // +144
    Vector relative;     // +160
    Vector turned;       // +176
    Vector crossed;      // +192
  };
  GuestFrame<Locals, 272> t(g);
  PointVelocity(g, &t->velocity_a, a, point);
  PointVelocity(g, &t->velocity_b, b, point);
  Difference(g, &t->relative, &t->velocity_a, &t->velocity_b);
  const double closing = -Dot(g, &t->relative, normal);
  if (!(closing > 0.0)) {
    return 0.0f;
  }
  // Each body's ((r x n) I^-1) x r.
  t->angular_a.w = 0.0f;
  Difference(g, &t->r, point, &a->unknown_16);
  Copy(g, &t->angular_a, Cross(g, &t->crossed, &t->r, normal));
  Copy(g, &t->angular_a, Rotate(g, &t->crossed, &a->world_inverse_inertia, &t->angular_a));
  Copy(g, &t->angular_a, Cross(g, &t->crossed, &t->angular_a, &t->r));
  t->angular_b.w = 0.0f;
  Difference(g, &t->r, point, &b->unknown_16);
  Copy(g, &t->angular_b, Cross(g, &t->crossed, &t->r, normal));
  Rotate(g, &t->turned, &b->world_inverse_inertia, &t->angular_b);
  Copy(g, &t->angular_b, &t->turned);
  Copy(g, &t->angular_b, Cross(g, &t->crossed, &t->angular_b, &t->r));

  Add(g, &t->angular_a, &t->angular_b);
  const double angular = Dot(g, &t->angular_a, normal);
  const float masses = b->inverse_mass + a->inverse_mass;
  const float effective_mass = 1.0f / float(double(masses) + angular);
  a->effective_mass = effective_mass;
  return float(double(effective_mass) * closing);
}

// RigidBody::SetAngularVelocity: stored as the angular momentum.
void game::RigidBodySetAngularVelocity(Guest& g, RigidBody* body, const Vector* angular_velocity) {
  struct Locals {
    Vector in_body;   // +80
    Vector momentum;  // +96
    Vector turned;    // +112
  };
  GuestFrame<Locals, 160> t(g);
  Scalar(g);
  t->in_body.w = 0.0f;
  t->momentum.w = 0.0f;
  Copy(g, &t->in_body, InverseRotate(g, &t->turned, &body->orientation, angular_velocity));
  t->momentum.x = body->inertia.x * t->in_body.x;
  t->momentum.y = body->inertia.y * t->in_body.y;
  t->momentum.z = body->inertia.z * t->in_body.z;
  Copy(g, &body->unknown_400, Rotate(g, &t->turned, &body->orientation, &t->momentum));
  RigidBodyUpdateAngularVelocity(g, body);
}

// RigidBody::ApplyImpulses: like Integrate without moving the body.
void game::RigidBodyApplyImpulses(Guest& g, RigidBody* body, double step) {
  if (IsFixed(body)) {
    return;
  }
  struct Locals {
    Vector scaled;
  };
  GuestFrame<Locals, 144> t(g);
  Add(g, &body->unknown_400, Scaled(g, &t->scaled, &body->torque, step));
  CopyZero(g, &body->torque);
  RigidBodyUpdateAngularVelocity(g, body);
  Add(g, &body->momentum, Scaled(g, &t->scaled, &body->force, step));
  CopyZero(g, &body->force);
  RigidBodyUpdateVelocity(g, body);
}

// RigidBody::Integrate: +496 the gravity force.
void game::RigidBodyIntegrate(Guest& g, RigidBody* body, double dt) {
  if (IsFixed(body)) {
    return;
  }
  struct Locals {
    Vector scaled;    // +80
    Vector turn;      // +96
    Vector rotation;  // +112
  };
  GuestFrame<Locals, 208> t(g);
  Add(g, &body->unknown_400, Scaled(g, &t->scaled, &body->torque, dt));
  const float angular_damping = body->angular_damping;
  if (angular_damping > 0.0f) {
    ScaleBy(g, &body->unknown_400, OneMinus(angular_damping, dt));
  }
  CopyZero(g, &body->torque);
  RigidBodyUpdateAngularVelocity(g, body);

  const double spin = Length(g, &body->angular_velocity);
  if (spin > 0.0) {
    Scaled(g, &t->scaled, &body->angular_velocity, float(1.0 / spin));
    QuaternionFromAxisAngle(g, &t->turn, &t->scaled, float(spin * dt));
    SetOrientation(g, body, QuaternionMultiply(g, &t->rotation, &t->turn, &body->rotation));
    RigidBodyUpdateOrientation(g, body);
  }

  Add(g, &body->force, &body->unknown_496);
  Add(g, &body->momentum, Scaled(g, &t->rotation, &body->force, dt));
  const float linear_damping = body->unknown_160.y;
  if (linear_damping > 0.0f) {
    ScaleBy(g, &body->momentum, OneMinus(linear_damping, dt));
  }
  CopyZero(g, &body->force);
  RigidBodyUpdateVelocity(g, body);
  Add(g, &body->orientation.position, Scaled(g, &t->rotation, &body->velocity, dt));
  RigidBodyUpdateOrigin(g, body);
}

// RigidBody::Reset
void game::RigidBodyReset(Guest& g, RigidBody* body) {
  struct Locals {
    Vector gravity;  // +80
    Vector inertia;  // +96
  };
  GuestFrame<Locals, 176> t(g);
  g.Call(sub_8258C950, body, 0u, uint32_t(sizeof(RigidBody)));  // memset
  Scalar(g);
  body->fixed = 0;
  body->unknown_48 = kNoCap;
  CopyZero(g, &body->force);
  body->unknown_160.y = 0.0f;
  body->unknown_160.x = 0.0f;
  CopyZero(g, &body->momentum);
  SetMass(g, body, 1.0);
  t->gravity = Vector{0.0f, kGravity, 0.0f, 0.0f};
  SetGravity(g, body, &t->gravity);
  SetVelocity(g, body, At<Vector>(game::kZeroVector));
  body->spin_cap = kNoCap;
  CopyZero(g, &body->torque);
  body->angular_damping = 0.0f;
  CopyZero(g, &body->unknown_192);
  CopyZero(g, &body->unknown_400);
  SetIdentity(g, &body->orientation);
  t->inertia = Vector{kResetInertia, kResetInertia, kResetInertia, 0.0f};
  SetInertia(g, body, &t->inertia);
  SetOrientation(g, body, At<Vector>(kIdentityQuaternion));
  SetCenterOfMass(g, body, At<Vector>(game::kZeroVector));
  SetTranslation(g, &body->orientation, At<Vector>(game::kZeroVector));
  RigidBodyUpdateOrigin(g, body);
  RigidBodySetAngularVelocity(g, body, At<Vector>(game::kZeroVector));
  body->draw_matrix = 0;
  body->flags = 0;
}

// --- Overrides ---

#define SBX_RIGID_BODY_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// RigidBody::SetPosition: r3 the body, r4 the position.
extern "C" REX_FUNC(sub_820B65A8) {
  SBX_RIGID_BODY_FALLBACK(sub_820B65A8)
  game::RigidBodySetPosition(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::EffectiveMassAt: r3 the body, r4 the three floats out, r5 the
// point.
extern "C" REX_FUNC(sub_820B68D8) {
  SBX_RIGID_BODY_FALLBACK(sub_820B68D8)
  game::RigidBodyEffectiveMassAt(g, At<RigidBody>(ctx.r3.u32), At<f32_be>(ctx.r4.u32),
                                 At<Vector>(ctx.r5.u32));
}

// RigidBody::ContactImpulse: r3 the body, r4 the point, r5 the normal; the
// impulse in f1.
extern "C" REX_FUNC(sub_820B6B18) {
  SBX_RIGID_BODY_FALLBACK(sub_820B6B18)
  ctx.f1.f64 = double(game::RigidBodyContactImpulse(g, At<RigidBody>(ctx.r3.u32),
                                                    At<Vector>(ctx.r4.u32),
                                                    At<Vector>(ctx.r5.u32)));
}

// RigidBody::FrictionImpulse: r3 out, r4 the body, r5 the point, r6 the
// normal, f1 and f2 the limit's two factors. Returns out.
extern "C" REX_FUNC(sub_820B6BE8) {
  SBX_RIGID_BODY_FALLBACK(sub_820B6BE8)
  const Vector* out = game::RigidBodyFrictionImpulse(
      g, At<Vector>(ctx.r3.u32), At<RigidBody>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
      At<Vector>(ctx.r6.u32), ctx.f1.f64, ctx.f2.f64);
  ctx.r3.u64 = guest::AddressOf(out);
}

// RigidBody::UpdateOrigin, UpdateOrientation, UpdateVelocity,
// UpdateAngularVelocity: r3 the body.
extern "C" REX_FUNC(sub_820B6D10) {
  SBX_RIGID_BODY_FALLBACK(sub_820B6D10)
  game::RigidBodyUpdateOrigin(g, At<RigidBody>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820B6DD8) {
  SBX_RIGID_BODY_FALLBACK(sub_820B6DD8)
  game::RigidBodyUpdateOrientation(g, At<RigidBody>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820B6F68) {
  SBX_RIGID_BODY_FALLBACK(sub_820B6F68)
  game::RigidBodyUpdateVelocity(g, At<RigidBody>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820B7318) {
  SBX_RIGID_BODY_FALLBACK(sub_820B7318)
  game::RigidBodyUpdateAngularVelocity(g, At<RigidBody>(ctx.r3.u32));
}

// RigidBody::ContactImpulseWith: r3 body A, r4 the point, r5 the normal, r6
// body B; the impulse in f1.
extern "C" REX_FUNC(sub_820B7168) {
  SBX_RIGID_BODY_FALLBACK(sub_820B7168)
  RigidBody* a = At<RigidBody>(ctx.r3.u32);
  RigidBody* b = At<RigidBody>(ctx.r6.u32);
  if (!game::RigidBodyContactImpulseWithIsNative(a, b)) {
    __imp__sub_820B7168(ctx, base);
    return;
  }
  ctx.f1.f64 = double(game::RigidBodyContactImpulseWith(g, a, At<Vector>(ctx.r4.u32),
                                                        At<Vector>(ctx.r5.u32), b));
}

// RigidBody::SetAngularVelocity: r3 the body, r4 the angular velocity.
extern "C" REX_FUNC(sub_820B73A0) {
  SBX_RIGID_BODY_FALLBACK(sub_820B73A0)
  game::RigidBodySetAngularVelocity(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::ApplyImpulses and Integrate: r3 the body, f1 the step.
extern "C" REX_FUNC(sub_820B7458) {
  SBX_RIGID_BODY_FALLBACK(sub_820B7458)
  game::RigidBodyApplyImpulses(g, At<RigidBody>(ctx.r3.u32), ctx.f1.f64);
}

extern "C" REX_FUNC(sub_820B74F8) {
  SBX_RIGID_BODY_FALLBACK(sub_820B74F8)
  game::RigidBodyIntegrate(g, At<RigidBody>(ctx.r3.u32), ctx.f1.f64);
}

// RigidBody::Reset: r3 the body.
extern "C" REX_FUNC(sub_820B7670) {
  SBX_RIGID_BODY_FALLBACK(sub_820B7670)
  game::RigidBodyReset(g, At<RigidBody>(ctx.r3.u32));
}
