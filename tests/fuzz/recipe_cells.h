#pragma once

#include "recipe/building_lists.h"
#include "gmxsweep.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

inline constexpr std::uint32_t Materials = 4;

/// Stops the fuzzer over anything the game couldn't draw
inline void CheckSound(const gmxsweep::Cell& cell)
{
	for (const auto& vertex : cell.vertices)
	{
		for (const float v : {vertex.position[0], vertex.position[1], vertex.position[2], vertex.uv[0], vertex.uv[1]})
		{
			if (!std::isfinite(v))
				std::abort();
		}
	}
	for (const auto& part : cell.parts)
	{
		if (part.material >= Materials || part.indices.size() % 3)
			std::abort();
		for (const auto i : part.indices)
		{
			if (i >= cell.vertices.size())
				std::abort();
		}
	}
}

/// Each of the recipes with something in its shared lists
inline const std::vector<gmxrecipes::Recipe>& Recipes()
{
	static const std::vector<gmxrecipes::Recipe> recipes = [] {
		std::vector<gmxrecipes::Recipe> all = {OneStyle(40.0, 24.0), gmx::recipe::SurfaceRecipe(), gmx::recipe::PanelRecipe()};
		for (std::size_t r = 1; r < all.size(); ++r)
		{
			for (int material = 0; material < 3; ++material)
				all[r].sharedRows[0].Add({static_cast<double>(material)});
		}
		return all;
	}();
	return recipes;
}
