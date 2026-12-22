#include "gmx/world/ground_look.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace gmx::world;

TEST(GroundLook, ReadsItsKeys)
{
	auto vmt = ParseVmt("\"LightmappedGeneric\"\n{\n\"%groundscale\" \"0.5\"\n\"%groundbreakup\" \"0\"\n\"%groundpatches\" \"3\"\n"
						"\"%groundrelief\" \"2\"\n\"%groundtint1\" \"[0.5 1 .25]\"\n\"%groundtint2\" \"{255 0 51}\"\n\"%detailtint\" \"[2 1 1]\"\n\"%detailground\" \"0.5\"\n}\n");
	ASSERT_TRUE(vmt);
	auto look = ReadGroundLook(*vmt);
	EXPECT_FLOAT_EQ(look.scale, 0.5f);
	EXPECT_FALSE(look.breakup);
	EXPECT_FLOAT_EQ(look.patches, 1.0f);
	EXPECT_FLOAT_EQ(look.relief, 2.0f);
	EXPECT_FLOAT_EQ(look.tints[0][2], 0.25f);
	EXPECT_FLOAT_EQ(look.tints[1][0], 1.0f);
	EXPECT_NEAR(look.tints[1][2], 0.2f, 1e-6f);
	EXPECT_FLOAT_EQ(look.detailTint[0], 2.0f);
	EXPECT_FLOAT_EQ(look.detailGround, 0.5f);
	EXPECT_FLOAT_EQ(look.detailSize, 1.0f);
}

TEST(GroundLook, OneTintIsBoth)
{
	auto vmt = ParseVmt("\"LightmappedGeneric\"\n{\n\"%groundtint1\" \"[0.5 0.5 0.5]\"\n}\n");
	ASSERT_TRUE(vmt);
	auto look = ReadGroundLook(*vmt);
	EXPECT_FLOAT_EQ(look.tints[1][0], 0.5f);
}

TEST(GroundLook, NoiseRepeatsAndIsSmooth)
{
	for (int i = 0; i < 200; ++i)
	{
		double x = -40.0 + i * 1.37, y = 90.0 - i * 0.61;
		float n = GroundNoise(x, y, 5);
		EXPECT_GE(n, 0.0f);
		EXPECT_LE(n, 1.0f);
		EXPECT_NEAR(n, GroundNoise(x + GroundNoiseCells, y - GroundNoiseCells, 5), 1e-5f);
		EXPECT_LT(std::abs(n - GroundNoise(x + 0.001, y, 5)), 0.01f);
		double far = 1.2e7 + i * 311.0;
		EXPECT_NEAR(GroundNoise(far / 700.0, 0.5, 5), GroundNoise(GroundNoisePlace(far, 700.0), 0.5, 5), 1e-4f);
	}
}

TEST(GroundLook, PatchesKeepTheirShare)
{
	EXPECT_EQ(GroundPatch(0.0f, 1.0f, 1.0f), 0.0f);
	EXPECT_EQ(GroundPatch(1.0f, 0.0f, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(GroundPatch(0.3f, 0.9f, 0.0f), 0.3f);
	for (float weight : {0.25f, 0.5f, 0.75f})
	{
		double sum = 0.0;
		const int side = 200;
		for (int i = 0; i < side * side; ++i)
			sum += GroundPatch(weight, GroundNoise(i % side * 0.37, i / side * 0.37, 9), 1.0f);
		EXPECT_NEAR(sum / (side * side), weight, 0.03) << weight;
	}
}
