#pragma once

#include "gmx/math/vector.h"

#include <algorithm>
#include <array>

namespace gmx::world
{
	/// The sky's light on a surface facing up, and what comes up off the ground onto one facing down. One facing sideways
	/// gets half of each
	struct SkyLight
	{
		math::Vector3d sky;
		math::Vector3d ground;

		math::Vector3d On(const math::Vector3d& normal) const
		{
			double up = std::clamp(normal.z * 0.5 + 0.5, 0.0, 1.0);
			return ground + (sky - ground) * up;
		}

		/// As an ambient cube: x, -x, y, -y, z, -z
		std::array<math::Vector3f, 6> Cube() const
		{
			auto side = ((sky + ground) * 0.5).ToFloat();
			return {side, side, side, side, sky.ToFloat(), ground.ToFloat()};
		}
	};

	/// How much of its light the open ground gives back
	inline constexpr double GroundReflectivity = 0.2;

	/// The sky's brightness against a high sun's, by the sine of the sun's elevation. Dark from 6 degrees under the
	/// horizon, a tenth then for the night, and full from 20 degrees up
	inline double SkyBrightness(double height)
	{
		constexpr double Night = 0.1, Dark = -0.105, Full = 0.342;
		double t = std::clamp((height - Dark) / (Full - Dark), 0.0, 1.0);
		return Night + (1.0 - Night) * t * t * (3.0 - 2.0 * t);
	}

	/// How much of the sun's light is left, by the sine of its elevation: faded out over the last 3 degrees above the
	/// horizon
	inline double SunBrightness(double height)
	{
		return std::clamp(height / 0.0523, 0.0, 1.0);
	}

	/// The light of a sky whose map gives it ambient with the sun toward mapSun, with the sun toward sun now, giving off
	/// sunlight
	inline SkyLight SkyLightOf(const math::Vector3d& ambient, const math::Vector3d& mapSun, const math::Vector3d& sun, const math::Vector3d& sunlight)
	{
		SkyLight light;
		light.sky = ambient * (SkyBrightness(sun.z) / SkyBrightness(mapSun.z));
		light.ground = (light.sky + sunlight * std::max(sun.z, 0.0)) * GroundReflectivity;
		return light;
	}
}
