#pragma once

// gmxc: triangles and flat pictures that go with the sweeps, as lists for the surface and panel recipes (src/recipe/lua),
// which the game makes them with

#include "bsplib.h"
#include "dvector.h"
#include "gmxrecipes.h"
#include "gmxsweep.h"

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

/// Triangles of a material, clockwise seen from the front
struct GmxcSurface
{
	struct Vertex
	{
		DVector position;
		double uv[2];
	};

	std::uint32_t material = 0;
	bool collides = false;
	std::vector<Vertex> vertices;
	std::vector<std::uint16_t> indices;
};

/// Rectangles on a plane, drawn and never solid. They face the way right crossed with up does
struct GmxcPanel
{
	struct Quad
	{
		/// From origin along right and up, in QuadStep units
		std::int16_t left, right, top, bottom;
		/// The texels at its left top and right bottom, in sixteenths
		std::uint16_t u0, v0, u1, v1;
	};
	static constexpr double QuadStep = 1.0 / 32.0;

	DVector origin, right, up;
	std::uint32_t material = 0;
	std::vector<Quad> quads;
};

struct GmxcCellSurfaces
{
	std::vector<GmxcSurface> surfaces;
	std::vector<GmxcPanel> panels;
};

/// All of them by their sweep cell, by y, then x. Each cell's are let go once they're written
void GmxcWriteSurfaces( gmxrecipes::Writer &writer, std::map<std::pair<int, int>, GmxcCellSurfaces> &cells, const gmxsweep::Data &sweeps );
