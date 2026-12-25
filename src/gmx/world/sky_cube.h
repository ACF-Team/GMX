#pragma once

#include "gmx/math/vector.h"
#include "gmx/world/atmosphere.h"
#include "gmx/world/vtf.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// A small cubemap of a map's sky, for what mirrors its surroundings on a map without any of its own

namespace gmx::world
{
	/// Linear, by the way looked at
	using SkyColour = std::function<math::Vector3d(const math::Vector3d& way)>;

	/// The air near the ground and the ground under it, by day: the shaders make a cubemap as dark as the evening is.
	/// Nullopt without air that shows or without a star
	std::optional<SkyColour> AirColour(const Heavens& heavens);

	/// A skybox's sides, in the order of materials/skybox's rt, lf, bk, ft, up and dn. One that isn't there is black
	using SkyboxSides = std::array<std::optional<Texture>, 6>;
	inline constexpr std::array SkyboxSuffixes{"rt", "lf", "bk", "ft", "up", "dn"};
	SkyColour SkyboxColour(SkyboxSides sides);

	/// Where a way is on its side of a skybox, 0 to 1 from the picture's upper left, as the engine's MakeSkyVec lays them out.
	/// The way's largest axis is 1 or -1
	std::array<float, 2> PlaceOnSkybox(int side, float x, float y, float z);

	/// size: a side's, a power of two. hdr: half floats, else 8 bits
	std::vector<std::uint8_t> CubemapVtf(const SkyColour& colour, int size, bool hdr);
}
