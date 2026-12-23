#pragma once

#include "gmx/math/vector.h"
#include "gmx/world/heavens.h"

#include <cstdint>
#include <optional>

// The Heavens (world/atmosphere.h) of the server and of the client as they are now, made of the entities there are.
// The entities' Lua (air/entities_lua.h) says what their keys are: the server's when one's set, the client's each frame,
// before it's drawn. Drag, the gmx table and the renderer (DrawHost::Heavens) read it here. Game thread only

namespace gmx::air
{
	enum class Realm
	{
		Server,
		Client,
	};

	/// Good until the next call
	const world::Heavens& HeavensNow(Realm realm);

	/// Whether anything's drag there isn't as physenv's air density has it
	bool ChangesDrag(Realm realm);

	/// An entity with its keys, by its handle in part.id. now: CurTime
	void SetPart(Realm realm, const world::HeavenPart& part, double now);
	void RemovePart(Realm realm, int id);
	void SetTime(Realm realm, double now);

	/// The map's multiplier on physenv's air density, until ForgetHeavens. Nullopt for what the map says
	void SetOutsideAir(Realm realm, std::optional<double> outside);
	double OutsideAir(Realm realm);

	/// How long a server frame is
	void SetTickInterval(double seconds);
	/// Before each of them: where the server's parts are, and by where they were how they move
	void BeginServerFrame();

	/// For a new Lua state, which has none yet
	void ForgetHeavens(Realm realm);

	/// How something moved between two of its places
	struct Motion
	{
		math::Vector3d velocity;
		math::Vector3d spin;
	};
	Motion MotionBetween(const math::Matrix3x4d& from, const math::Matrix3x4d& to, double seconds);
	/// The slower of two, so that being put somewhere else isn't a move
	Motion Slower(const Motion& a, const Motion& b);
}
