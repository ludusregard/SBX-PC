// The physics and vehicle accessors native code calls by name
// (vehicle_accessors.cpp; the rest are only the game's).

#pragma once

#include "game/collision.h"
#include "game/physics.h"
#include "game/vehicle.h"

namespace game {

// RigidBody::Field80: the body's rotation (a quaternion).
Vector* RigidBodyRotation(RigidBody* body);
// Vehicle::Identity: the body's place on the route.
RoutePosition* VehicleRoutePosition(Vehicle* vehicle);
// Contact::Strength
double GetContactStrength(guest::Guest& g, const Contact* contact);
// Vehicle::Float2224: the revs.
double VehicleRevs(guest::Guest& g, const Vehicle* vehicle);
// CollisionObject::AddResponseGroups
void AddResponseGroups(CollisionObject* object, uint32_t groups);

}  // namespace game
