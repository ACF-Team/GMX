#pragma once

#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"

// Flat land from high up as the planet it's a map of: x goes around it by its radius and y up to its poles, 0 on the
// equator. It's bent around the eye, so what's right under it stays there, and what's near it isn't bent at all. The
// shaders bend what they draw (dx9.slang's dx9_bent), this is the same for picking what to draw

namespace gmx::world
{
	struct LandBend
	{
		/// 0 for flat to 1 for all the way round
		double share = 0.0;
		double radius = 0.0;
		/// The eye's over the sea, and where it is
		double height = 0.0;
		math::Vector3d eye;
		/// How far north that is, in radians
		double north = 0.0;

		math::Vector3d Of(const math::Vector3d& point) const;
		/// Around what a box is bent to, a little more than that
		partition::Bounds Of(const partition::Bounds& bounds) const;
	};
}
