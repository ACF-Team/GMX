#pragma once

#include "recipe/building_lists.h"
#include "recipe/liquid.h"
#include "gmxsweep.h"

#include <cmath>
#include <cstddef>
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

/// The same over liquids
inline void CheckSound(const gmx::recipe::LiquidSurface& surface, std::size_t bodies)
{
	for (const auto& corner : surface.corners)
	{
		for (const double v : {double{corner.x}, double{corner.y}, double{corner.z}, double{corner.depth}, double{corner.flow[0]}, double{corner.flow[1]}, double{corner.share}, corner.otherHeight})
		{
			if (!std::isfinite(v))
				std::abort();
		}
	}
	for (const auto& triangle : surface.triangles)
	{
		if (triangle.body >= bodies || (triangle.other != gmx::recipe::NoLiquid && triangle.other >= bodies))
			std::abort();
		for (const auto c : triangle.corners)
		{
			if (c >= surface.corners.size())
				std::abort();
		}
	}
	for (const auto& drop : surface.drops)
	{
		if (drop.body >= bodies || drop.pointCount < 2 || drop.pointFirst + drop.pointCount > surface.points.size())
			std::abort();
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
		auto& liquid = all.emplace_back(gmx::recipe::LiquidRecipe());
		for (int body = 0; body < 3; ++body)
		{
			liquid.sharedRows[gmx::recipe::LiquidBodies].Add({1, 2, 32, 0, 100.0 * body, 64, 0, 0, 0, 512, 0});
			liquid.sharedRows[gmx::recipe::LiquidRings].Add({static_cast<double>(body), 5});
			liquid.sharedRows[gmx::recipe::LiquidRivers].Add({static_cast<double>(body), 5000, 0, 0, 0, 0});
			for (int corner = 0; corner < 5; ++corner)
				liquid.sharedRows[gmx::recipe::LiquidCorners].Add({(corner * 2 % 5) * 700.0, (corner * 3 % 5) * 500.0 + body});
		}
		return all;
	}();
	return recipes;
}
