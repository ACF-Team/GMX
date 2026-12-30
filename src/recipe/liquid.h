#pragma once

#include <array>
#include <cstdint>
#include <vector>

// What a recipe makes of liquids: where they are, not how they're drawn

namespace gmx::recipe
{
	struct LiquidBody
	{
		/// MATERIALS, -1 for none: from over it and from under it
		std::int32_t material, under;
		/// CONTENTS_WATER or CONTENTS_SLIME
		std::uint32_t contents;
		/// 1 + the one of SEAS it is, 0 for none
		std::uint32_t sea;
		/// A level one's surface, and how far down it reaches
		double height, depth;
		/// How far it can be moved down and up from there
		double low, high;
		double flow, blend;
		/// The brush model of the entity that moves it, 0 for none
		std::uint32_t model;
	};

	/// A run of corners, in the world. Inside of a body is what an odd number of its rings go round
	struct LiquidRing
	{
		std::uint32_t body;
		std::uint32_t cornerFirst, cornerCount;
	};

	struct Liquids
	{
		std::vector<LiquidBody> bodies;
		std::vector<LiquidRing> rings;
		std::vector<std::array<double, 2>> corners;
	};

	/// Where the surface isn't level, or flows. From the square's corner
	struct LiquidCorner
	{
		float x, y, z;
		/// How far down there's liquid
		float depth;
		/// Units a second
		float flow[2];
		/// How much of another body it is there, 0 to 1, and that one's surface, in the world
		float share;
		double otherHeight;
		/// Whether the other is there. The game's to find out
		bool other = false;
		/// The flow its ripples go by, the game's too: they have turned into the other's when it's half that one
		float ripples[2] = {0.0f, 0.0f};
	};

	inline constexpr std::uint32_t NoLiquid = 0xFFFFFFFF;

	struct LiquidTriangle
	{
		/// Anticlockwise from above
		std::uint32_t corners[3];
		/// Of the recipe's own. other: the one it runs into or comes out of, or NoLiquid
		std::uint32_t body, other;
		/// 1 into the other, 2 out of it
		std::uint32_t way;
	};

	/// Where it falls: from one point to the next
	struct LiquidDrop
	{
		std::uint32_t body;
		std::uint32_t pointFirst, pointCount;
	};

	struct LiquidDropPoint
	{
		float x, y, z;
		/// Which way it comes to there or goes on, level and one unit long
		float way[2];
		float width, depth, speed;
	};

	/// What a square has
	struct LiquidSurface
	{
		std::vector<LiquidCorner> corners;
		std::vector<LiquidTriangle> triangles;
		std::vector<LiquidDrop> drops;
		std::vector<LiquidDropPoint> points;
	};
}
