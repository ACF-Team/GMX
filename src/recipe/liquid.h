#pragma once

#include <array>
#include <cstdint>
#include <vector>

// What a recipe makes of liquids: where they are and not how they're drawn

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
}
