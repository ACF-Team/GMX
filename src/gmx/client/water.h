#pragma once

#include "gmx/math/vector.h"

#include <vector>

// Water's surface as GMX draws it itself (IGmxShaderApi::DrawWater), over all that isn't see-through and under what is.
// How it looks is its material's, read again for each view: what's changed in it shows at once. A material made for the
// game's own water says nothing of GMX's keys, those are worked out from what it does say

namespace gmx::client
{
	/// A level rectangle of it, in the world
	struct WaterSquare
	{
		/// IMaterial
		void* material = nullptr;
		double x0 = 0.0;
		double y0 = 0.0;
		double x1 = 0.0;
		double y1 = 0.0;
		double surface = 0.0;
	};

	/// Whether it draws a material's: with its shader API, gmx_water_quality over 0 and no $gmx_oldwater. Main thread
	bool DrawsWater(void* material);
	/// $gmx_mirror: it's to have the engine's own drawing of what it mirrors, from over it. Main thread
	bool MirrorsExactly(void* material);

	/// The water the view being drawn has, until DrawWater. frame is where the view's own coordinates start
	void KeepWater(std::vector<WaterSquare> squares, const math::Vector3d& frame);
	/// Once all that isn't see-through is drawn in that view. False for none
	bool DrawWater();
}
