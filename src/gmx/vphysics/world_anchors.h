#pragma once

#include "gmx/math/vector.h"

// A constraint keeps where it's attached as floats relative to each object. The world's object is at the map's origin:
// a rope tied to the world at 2^20 is inches off, at 2^24 feet. Far out, what's attached to the world is attached to a
// static object near it instead, a small box nothing collides with, on a grid so contraptions share them

namespace gmx::vphysics
{
	struct GamePhysicsObject;

	/// Static, and at the origin
	bool IsWorldObject(GamePhysicsObject* object);

	/// The one near a place, made when there's none yet. Null when it can't be, or for the client's objects.
	/// They stay until their environment goes. Main thread
	GamePhysicsObject* WorldAnchorNear(GamePhysicsObject* world, const math::Vector3d& position);

	/// From the deletion hook
	void ForgetWorldAnchor(const void* object);
}
