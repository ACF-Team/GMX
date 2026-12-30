#pragma once

#include "gmx/level/sweeps.h"

#include <cstdint>
#include <span>
#include <vector>

// A cell's walls that glow and light the ground in front of them ($gmx_glowlight, world/glow.h), each as a line on the ground
// with heights. A far off box's four are one

namespace gmx::level
{
	struct GlowWall
	{
		/// From the cell's corner. Its outer side is on the right, going from one to the other. A box: its middle, and half its sides
		float from[2]{}, to[2]{};
		float low = 0.0f, high = 0.0f;
		/// The ground's height there
		float foot = 0.0f;
		/// Its texture's u at from and at to, v at high and at low, once across it. A box: how much of its walls glows like each of its
		/// materials, and which way its first side goes, in radians
		float texel[4]{};
		/// Its material's light, from the 8th bit its wall's number, from the 16th a box's second material's light, and GlowWallBox
		std::uint32_t what = 0;
	};
	inline constexpr std::uint32_t GlowWallBox = 1u << 31;

	/// As the shader has it: gmx_shaderapi.h's GmxGlowWall
	struct PackedGlowWall
	{
		float from[2]{};
		/// Half floats: to from from, or a box's as it is, then the rest in GlowWall's order
		std::uint16_t rest[10]{};
		std::uint32_t what = 0;
	};
	static_assert(sizeof(PackedGlowWall) == 32);
	PackedGlowWall Packed(const GlowWall& wall);

	/// What walls of a material give, by its place in the map's materials
	struct GlowSurface
	{
		/// The light, 0 for none
		int light = 0;
		/// Its texture's, in texels
		float width = 1.0f, height = 1.0f;
		/// Its vertices' alpha is their wall's number
		bool numbered = false;
		/// Far off boxes', whose texels say what they glow like
		bool far = false;
	};

	std::vector<GlowWall> GlowWallsOf(const BuiltSweeps& built, std::span<const GlowSurface> surfaces);
}
