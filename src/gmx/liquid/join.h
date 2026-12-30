#pragma once

#include "gmx/liquid/area.h"
#include "gmx/liquid/surface.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// Where liquids run into each other: a surface fades into what other liquid there is at its place, with that one's height
// and flow where it's all of it. Level ones that touch fade over the line between them

namespace gmx::liquid
{
	/// A square's surface as it's made
	struct Part
	{
		std::array<double, 3> corner;
		recipe::LiquidSurface near, far;
	};

	/// A level one, with its outline as it was drawn
	struct Outlined
	{
		const Area* area;
		std::vector<Area::Ring> rings;
	};

	/// How high the ground is near a place, false for none
	using Ground = std::function<bool(double x, double y, double z, double& height)>;

	/// Their corners' heights, flows and shares, and their triangles' others. What isn't there where a corner is has no share of
	/// it, and an open side that lies on another liquid is all of that one's. order gets a number for each body: a higher one's
	/// drawn over a lower one
	void Join(std::vector<Part>& parts, const std::vector<Outlined>& areas, const std::vector<recipe::LiquidBody>& bodies, const Ground& ground, std::vector<int>& order);

	/// Where outlines have a side in common, in the middle of the first one
	std::optional<std::array<double, 2>> TouchAt(const std::vector<Area::Ring>& a, const std::vector<Area::Ring>& b);

	/// Strips along the lines two areas of different materials touch at, each drawn over the other's side: half of it there, and
	/// less and less away from it. Within a rectangle from low to high
	std::vector<Part> Between(const std::vector<Outlined>& areas, const std::vector<recipe::LiquidBody>& bodies, const std::array<double, 2>& low, const std::array<double, 2>& high);
}
