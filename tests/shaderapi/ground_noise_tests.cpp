#include "shaderapi/groundnoise.h"

#include "gmx/world/ground_look.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

TEST(GroundNoise, TextureIsTheNoiseGrassGoesBy)
{
	std::vector<unsigned char> texels(static_cast<std::size_t>(GROUND_NOISE_TEXELS) * GROUND_NOISE_TEXELS);
	FillGroundNoise(texels.data());
	const double cells = static_cast<double>(GROUND_NOISE_CELLS) / GROUND_NOISE_TEXELS;
	double most = 0.0, sum = 0.0;
	int count = 0;
	for (std::uint32_t y = 0; y < GROUND_NOISE_TEXELS; y += 7)
	{
		for (std::uint32_t x = 0; x < GROUND_NOISE_TEXELS; x += 5, ++count)
		{
			const double off = std::abs(texels[static_cast<std::size_t>(y) * GROUND_NOISE_TEXELS + x] / 255.0 - gmx::world::GroundNoise(x * cells, y * cells, 17));
			most = std::max(most, off);
			sum += off;
		}
	}
	EXPECT_LT(most, 0.51 / 255.0);
	EXPECT_LT(sum / count, 0.3 / 255.0);
}

TEST(GroundNoise, InBetweenItsTexels)
{
	std::vector<unsigned char> texels(static_cast<std::size_t>(GROUND_NOISE_TEXELS) * GROUND_NOISE_TEXELS);
	FillGroundNoise(texels.data());
	const auto at = [&](std::uint32_t x, std::uint32_t y) { return texels[static_cast<std::size_t>(y % GROUND_NOISE_TEXELS) * GROUND_NOISE_TEXELS + x % GROUND_NOISE_TEXELS] / 255.0; };
	const double cells = static_cast<double>(GROUND_NOISE_CELLS) / GROUND_NOISE_TEXELS;
	double most = 0.0, sum = 0.0;
	const std::uint32_t places = 40000;
	for (std::uint32_t n = 0; n < places; ++n)
	{
		// also over the edge, where it starts again
		const std::uint32_t x = n * 2654435761u >> 21, y = n * 2246822519u >> 21;
		const double u = (n % 13) / 13.0, v = (n % 11) / 11.0;
		const double mixed = std::lerp(std::lerp(at(x, y), at(x + 1, y), u), std::lerp(at(x, y + 1), at(x + 1, y + 1), u), v);
		const double off = std::abs(mixed - gmx::world::GroundNoise((x + u) * cells, (y + v) * cells, 17));
		most = std::max(most, off);
		sum += off;
	}
	// straight lines in place of curves, the most between the corners of the finer cells
	EXPECT_LT(most, 0.04);
	EXPECT_LT(sum / places, 0.006);
}
