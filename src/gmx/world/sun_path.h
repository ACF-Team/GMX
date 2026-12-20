#pragma once

#include "gmx/math/vector.h"

#include <cmath>
#include <numbers>

namespace gmx::world
{
	/// The way to the sun at an hour of a day cycle, for a sun that's toward noon at noon. It turns as on an equinox
	/// day: up in the east, down in the west, through noon's place, and as far under the horizon at midnight as it's
	/// over it at noon
	inline math::Vector3d DayCycleSun(const math::Vector3d& noon, double hour)
	{
		math::Vector3d up{0.0, 0.0, 1.0};
		math::Vector3d flat{noon.x, noon.y, 0.0};
		double across = math::Length(flat);
		// the pole, square to noon: away from it, up by the noon sun's height from the zenith
		auto pole = across > 1e-9 ? flat * (-noon.z / across) + up * across : math::Vector3d{0.0, 1.0, 0.0};
		double angle = (12.0 - hour) * std::numbers::pi / 12.0;
		return noon * std::cos(angle) + math::Cross(pole, noon) * std::sin(angle);
	}
}
