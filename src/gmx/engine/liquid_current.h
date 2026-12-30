#pragma once

#include "gmx/math/vector.h"
#include "gmx/platform/module.h"

#include <cstddef>
#include <expected>
#include <string>

// Rivers carry players as trigger_push does: with base velocity, which moves them and doesn't add up. The server's movement and
// the client's prediction of it both ask here, before each move

namespace gmx::engine
{
	/// Of a player's, on either side, by the names their tables have them
	struct PlayerMoveFields
	{
		/// m_vecBaseVelocity, m_fFlags, m_nWaterLevel
		std::ptrdiff_t baseVelocity = 0;
		std::ptrdiff_t flags = 0;
		std::ptrdiff_t waterLevel = 0;

		static std::expected<PlayerMoveFields, std::string> Locate(const ModuleImage& image);
	};

	/// feet: in the world
	void CarryPlayer(std::byte* player, const PlayerMoveFields& fields, const math::Vector3d& feet);
	/// The base velocity it gives, zero for none. waterLevel: 0 dry, 1 the feet, 2 the waist, 3 the eyes
	math::Vector3d CurrentAt(const math::Vector3d& feet, int waterLevel);
}
