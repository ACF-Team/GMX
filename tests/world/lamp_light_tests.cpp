#include "gmx/world/lamp_light.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace gmx::world;

TEST(LampLight, ReadsAMapsLamps)
{
	const auto lights = ReadLampLights(R"("lamps"
{
	"lamp" { "model" "Models\City\Tall.mdl" "color" "255 0 128" "brightness" "2.5" "distance" "2000" "offset" "178 0 620" "back" "0.25" "size" "30" "above" "0.1" "group" "City_Lights" }
	"lamp" { "model" "models/city/short.mdl" }
	"lamp" { "brightness" "3" }
	"other" "x"
})");
	ASSERT_EQ(lights.size(), 2u);
	EXPECT_EQ(lights[0].model, "models/city/tall.mdl");
	EXPECT_FLOAT_EQ(lights[0].colour[0], 1.0f);
	EXPECT_FLOAT_EQ(lights[0].colour[1], 0.0f);
	EXPECT_NEAR(lights[0].colour[2], 0.2195f, 1e-3f);
	EXPECT_FLOAT_EQ(lights[0].brightness, 2.5f);
	EXPECT_FLOAT_EQ(lights[0].distance, 2000.0f);
	EXPECT_FLOAT_EQ(lights[0].offset[0], 178.0f);
	EXPECT_FLOAT_EQ(lights[0].offset[2], 620.0f);
	EXPECT_FLOAT_EQ(lights[0].back, 0.25f);
	EXPECT_FLOAT_EQ(lights[0].size, 30.0f);
	EXPECT_FLOAT_EQ(lights[0].above, 0.1f);
	EXPECT_EQ(lights[0].group, "City_Lights");
	EXPECT_EQ(lights[1].group, "");
	EXPECT_FLOAT_EQ(lights[1].brightness, 1.0f);
	EXPECT_FLOAT_EQ(lights[1].back, 1.0f);
	EXPECT_TRUE(ReadLampLights("").empty());
	EXPECT_TRUE(ReadLampLights("\"lamps\" \"no block\"").empty());
}

TEST(LampLight, PoolsFallOffToNothing)
{
	EXPECT_FLOAT_EQ(LampPool(0.0f, 0.0f, 500.0f, 1600.0f, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(LampPool(1600.0f, 0.0f, 500.0f, 1600.0f, 1.0f), 0.0f);
	EXPECT_FLOAT_EQ(LampPool(0.0f, 1e6f, 500.0f, 1600.0f, 1.0f), 0.0f);
	for (float away = 0.0f; away < 1600.0f; away += 10.0f)
		EXPECT_GE(LampPool(away, 0.0f, 500.0f, 1600.0f, 1.0f), LampPool(away + 10.0f, 0.0f, 500.0f, 1600.0f, 1.0f));
}

TEST(LampLight, LessGoesBehindThePost)
{
	EXPECT_NEAR(LampPool(0.0f, 0.0f, 500.0f, 1600.0f, 0.25f), std::lerp(0.25f, 1.0f, 0.9446f), 1e-3f) << "right under it";
	EXPECT_FLOAT_EQ(LampPool(600.0f, 0.0f, 500.0f, 1600.0f, 0.25f), LampPool(600.0f, 0.0f, 500.0f, 1600.0f, 1.0f));
	EXPECT_FLOAT_EQ(LampPool(-600.0f, 0.0f, 500.0f, 1600.0f, 0.25f), LampPool(600.0f, 0.0f, 500.0f, 1600.0f, 1.0f) * 0.25f);
}

TEST(LampLight, FluxIsThePoolsSum)
{
	// on squares of 8 units
	double ground = 0.0, walls = 0.0;
	for (int y = -200; y < 200; ++y)
	{
		for (int x = -200; x < 200; ++x)
		{
			const float ahead = (static_cast<float>(x) + 0.5f) * 8.0f, aside = (static_cast<float>(y) + 0.5f) * 8.0f;
			const double light = LampPool(ahead, aside, 500.0f, 1600.0f, 0.35f) * 64.0;
			ground += light;
			walls += light * std::hypot(ahead, aside) / 500.0;
		}
	}
	const auto flux = FluxOf(500.0f, 1600.0f, 0.35f);
	EXPECT_NEAR(flux.ground / ground, 1.0, 0.002);
	EXPECT_NEAR(flux.walls / walls, 1.0, 0.002);
}
