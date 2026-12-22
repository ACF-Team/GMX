#include "gmx/world/vtf.h"

#include <gtest/gtest.h>

using namespace gmx::world;

TEST(MeanColour, CountsOnlyOpaqueTexels)
{
	Texture texture;
	texture.width = texture.height = 4;
	texture.mips.push_back(std::vector<std::uint8_t>(64, 0));
	// the left half solid red
	for (int y = 0; y < 4; ++y)
	{
		for (int x = 0; x < 2; ++x)
		{
			auto* at = &texture.mips[0][static_cast<std::size_t>(y * 4 + x) * 4];
			at[2] = 255;
			at[3] = 255;
		}
	}
	auto mean = MeanColour(texture, 0.0f, 0.0f, 1.0f, 1.0f);
	EXPECT_FLOAT_EQ(mean[0], 1.0f);
	EXPECT_FLOAT_EQ(mean[1], 0.0f);
	EXPECT_FLOAT_EQ(mean[3], 0.5f);
	EXPECT_FLOAT_EQ(MeanColour(texture, 0.5f, 0.0f, 1.0f, 1.0f)[3], 0.0f);
}

TEST(MeanColour, ReadsDxt5)
{
	Texture texture;
	texture.width = texture.height = 4;
	texture.format = TexelFormat::Dxt5;
	// all of it the first alpha, 200, and the second colour, green
	texture.mips.push_back({200, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE0, 0x07, 0x55, 0x55, 0x55, 0x55});
	auto mean = MeanColour(texture, 0.0f, 0.0f, 1.0f, 1.0f);
	EXPECT_FLOAT_EQ(mean[0], 0.0f);
	EXPECT_FLOAT_EQ(mean[1], 1.0f);
	EXPECT_FLOAT_EQ(mean[3], 1.0f);
}
