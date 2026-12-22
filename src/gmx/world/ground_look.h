#pragma once

#include "gmx/world/vmt.h"

#include <array>
#include <cstdint>

// How a heightmap's ground material looks past its texture, from keys of its own .vmt:
//	"%groundscale"        world units a texel, 0.25 by default
//	"%groundbreakup"      1 (the default) hides the texture's repeats: it's laid shifted about, a patch at a time. 0 for one
//	                      whose pattern has to line up
//	"%groundpatches"      0 to 1, how ragged its edge is with the materials before it: a half share of it is patches of it
//	                      rather than an even mix
//	"%groundpatchsize"    how wide those are, in units
//	"%groundrelief"       how far the texture's light parts stand over its dark ones, in units, as the sun sees it
//	"%groundtint1", "%groundtint2"    "[r g b]" or "{r g b}", what it's coloured with, wandering from the one to the other
//	"%groundtintsize"     how far apart those are, in units
//	"%detailtint"         what its %detailtype's sprites are coloured with besides, 1 by default and over it to brighten
//	"%detailground"       0 to 1, how much of the ground's own colour they have in place of theirs, most at their feet
//	"%detailsize"         how big they are, 1 by default
// The shader has them as gmx_ground.slang, and the grass on it (detail_objects.h) keeps to the same patches

namespace gmx::world
{
	struct GroundLook
	{
		float scale = 0.25f;
		bool breakup = true;
		float patches = 0.0f;
		float patchSize = 512.0f;
		float relief = 0.0f;
		std::array<float, 3> tints[2] = {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
		float tintSize = 8192.0f;
		std::array<float, 3> detailTint{1.0f, 1.0f, 1.0f};
		float detailGround = 0.0f;
		float detailSize = 1.0f;
	};

	GroundLook ReadGroundLook(const Vmt& vmt);

	/// Noise repeats after this many cells
	inline constexpr int GroundNoiseCells = 256;

	/// A place along an axis in cells of a size, within the noise's repeat
	double GroundNoisePlace(double along, double size);

	/// 0 to 1, smooth, from cells of 1 with three finer octaves over them. gmx_ground.slang's GmxGroundNoise
	float GroundNoise(double x, double y, std::uint32_t seed);

	/// How much of a material covers those before it where its share there is weight and the noise is noise. The shader's
	/// GmxGroundPatch
	float GroundPatch(float weight, float noise, float patches);
}
