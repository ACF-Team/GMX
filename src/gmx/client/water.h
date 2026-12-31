#pragma once

#include "gmx/math/vector.h"
#include "gmx/liquid/area.h"

#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// Water's surface as GMX draws it itself (IGmxShaderApi::DrawWater), over all that isn't see-through and under what is.
// How it looks is its material's, read again for each view: what's changed in it shows at once. A material made for the
// game's own water says nothing of GMX's keys, those are worked out from what it does say

namespace gmx::client
{
	/// In place of its material's $gmx_liquidcolor, 0 to 255
	using WaterColor = std::optional<std::array<float, 3>>;

	/// A level piece of it, in the world
	struct WaterPiece
	{
		/// IMaterial
		void* material = nullptr;
		liquid::Piece corners{};
		double surface = 0.0;
		WaterColor color;
	};

	/// Triangles of a surface that's in video memory
	struct WaterRun
	{
		/// IMaterial
		void* material = nullptr;
		GmxWorldMesh mesh{};
		std::uint32_t first = 0, count = 0;
		/// Seen from both sides
		bool falls = false;
		/// Those with a higher one are drawn over the others
		int order = 0;
		/// How much further up than the mesh is what it runs into stands, where it's all of that one's
		double otherRise = 0.0;
		/// Times how fast it flows as it's made
		double flow = 1.0;
		/// Where the mesh's places are from, in the world
		math::Vector3d corner;
		WaterColor color;
	};

	/// Whether it draws a material's: with its shader API, gmx_water_quality over 0 and no $gmx_oldliquid. Main thread
	bool DrawsWater(void* material);
	/// $gmx_mirror: it's to have the engine's own drawing of what it mirrors, from over it. Main thread
	bool MirrorsExactly(void* material);

	/// The water the view being drawn has, until DrawWater. frame is where the view's own coordinates start
	void KeepWater(std::vector<WaterPiece> pieces, std::vector<WaterRun> runs, const math::Vector3d& frame);
	/// Once all that isn't see-through is drawn in that view. False for none
	bool DrawWater();
}
