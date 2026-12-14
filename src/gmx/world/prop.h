#pragma once

#include "gmx/math/vector.h"

#include <string>
#include <vector>

namespace gmx::world
{
	/// A model standing as a static prop
	struct Prop
	{
		std::string model;
		math::Vector3d origin;
		/// Pitch, yaw and roll, degrees
		math::Vector3f angles;
		float scale = 1.0f;
		int skin = 0;
		/// prop_static's fademindist and fademaxdist: it fades out between them. A fadeMax of 0 never fades, a negative
		/// fadeMin is fadeMax
		float fadeMin = -1.0f;
		float fadeMax = 0.0f;
		/// Baked light by .vvd vertex, linear. Empty for none: the ambient light and local lights light it
		std::vector<math::Vector3f> vertexLight;
	};
}
