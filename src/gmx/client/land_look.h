#pragma once

#include "gmx/math/vector.h"

#include <optional>

namespace gmx::level
{
	struct Level;
}

// What a map's land looks like from high up, for what the sky shows past its edges

namespace gmx::client
{
	struct LandLook
	{
		/// What share of the light its ground gives back along its edges
		math::Vector3d color{0.15, 0.16, 0.13};
		/// What its heightmaps reach, in the world. Nullopt without any
		struct Edges
		{
			math::Vector3d min;
			math::Vector3d max;
		};
		std::optional<Edges> edges;
	};

	/// Worked out once for a level. Main thread
	const LandLook& LandLookOf(const level::Level& level);
}
