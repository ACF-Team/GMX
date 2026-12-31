#pragma once

#include "gmx/math/vector.h"
#include "gmx/liquid/area.h"

#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// Water's surface as GMX draws it itself (IGmxShaderApi::DrawWater), over all that isn't see-through and under what is.
// How it looks is its material's, read again for each view: what's changed in it shows at once. A material made for the
// game's own water says nothing of GMX's keys, those are worked out from what it does say

namespace gmx::client
{
	/// In place of its material's $gmx_liquidcolor, 0 to 255
	using WaterColor = std::optional<std::array<float, 3>>;

	/// liquid::Piece, from somewhere near
	using WaterPiece = float[4][2];

	/// Level pieces of it
	struct WaterLevel
	{
		/// IMaterial
		void* material = nullptr;
		std::shared_ptr<const WaterPiece[]> pieces;
		int count = 0;
		/// Where they're from in the world, with how high they are
		math::Vector3d corner;
		WaterColor color;
	};

	/// Triangles of a surface that's in video memory
	struct WaterRun
	{
		/// IMaterial
		void* material = nullptr;
		/// Those with a higher one are drawn over the others
		int order = 0;
		/// From the view's frame, without its look
		GmxWaterDraw draw{};
		WaterColor color;
	};

	/// Whether it draws a material's: with its shader API, gmx_water_quality over 0 and no $gmx_oldliquid. Main thread
	bool DrawsWater(void* material);
	/// How far down in it something is still seen from over it. Infinite with an artist's own shader. Main thread
	double SeenDown(void* material, const WaterColor& color);
	/// $gmx_mirror: it's to have the engine's own drawing of what it mirrors, from over it. Main thread
	bool MirrorsExactly(void* material);

	/// The water the view being drawn has, until DrawWater. frame is where the view's own coordinates start
	void KeepWater(std::vector<WaterLevel> levels, std::vector<WaterRun> runs, const math::Vector3d& frame);
	/// Once all that isn't see-through is drawn in that view. False for none
	bool DrawWater();
}
