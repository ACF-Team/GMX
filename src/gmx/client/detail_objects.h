#pragma once

#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>

// A GMX map's detail sprites, as vbsp scatters a BSP's over its displacements. A ground material names its detail
// types as Source's do: "%detailtype" for its base texture, and "%detailtype2" to "%detailtype4" for a four-way blend's
// others. The types are detail.vbsp's, or those of the file worldspawn's "detailvbsp" names, and the sprites come from
// worldspawn's "detailmaterial" (detail/detailsprites by default). A spot on the ground takes the type of the texture the
// blend shows there, and in it a group and a sprite as vbsp picks them. Sprite details are drawn, model ones aren't.
// Spots under the sea, under the map's meshes and too steep for the sprite are left bare.
// They're made in square cells around the eye, on worker threads, the same spots each time, and each cell is one
// instanced draw from the render thread. All of them are drawn up to DetailFullDensity from the eye, then a share falling
// with the square of the distance, each kept one grown to cover for the rest. Each sprite has a rank, and those past their
// distance's share fade out dithered. The ranks go in bands, a quarter as many each, in cells twice as wide drawn twice as
// far, so far ground takes about as many sprites as near. A sprite takes the ground's baked light under it.
// They fade out from an env_detail_controller's "fademindist" to its "fademaxdist", as Source's do, or over the last
// quarter of DetailReach without one, both times gmx_detail_distance. Past them the ground has their colour (DetailGrowth),
// which far ones come to as well, and which is all there is of far ones from high over the ground

namespace gmx::client
{
	inline constexpr double DetailFullDensity = 1792.0;
	inline constexpr double DetailReach = 32768.0;

	/// In a view of the map, after its opaque surfaces. eye is in the world, visible whether a box in the world is in the
	/// view. Main thread
	void DrawDetailObjects(const math::Vector3d& frame, const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible);

	/// The view the ones drawn after it are for: each has its own cells around its eye. 0 until then. Main thread
	void SetDetailView(int id);
	void ForgetDetailView(int id);

	/// What a ground material's sprites look like from far off: their colour, linear, and how much of the ground they cover.
	/// Nullopt with none. Main thread
	struct Growth
	{
		std::array<float, 3> colour{};
		float cover = 0.0f;
	};
	std::optional<Growth> DetailGrowth(std::uint32_t material);

	/// Lets go of the sprites and the level they're for. Main thread
	void ReleaseDetailObjects();
}
