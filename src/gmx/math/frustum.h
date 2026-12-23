#pragma once

#include "gmx/math/vector.h"

#include <array>

namespace gmx::math
{
	/// A point is inside where normal . point >= distance
	struct FrustumPlane
	{
		Vector3f normal;
		float distance = 0.0f;
	};

	using Frustum = std::array<FrustumPlane, 6>;
}
