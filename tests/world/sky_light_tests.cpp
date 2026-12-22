#include "gmx/world/sky_light.h"

#include <gtest/gtest.h>

using gmx::math::Vector3d;
using namespace gmx::world;

namespace
{
	const Vector3d Ambient{0.2, 0.3, 0.4}, Sunlight{2.0, 1.8, 1.5}, High{0.6, 0.0, 0.8};
}

TEST(SkyLight, IsTheMapsWithItsOwnSun)
{
	auto light = SkyLightOf(Ambient, High, High, Sunlight);
	EXPECT_NEAR(light.On({0, 0, 1}).y, 0.3, 1e-12);
	EXPECT_NEAR(light.On({0, 0, -1}).x, (0.2 + 2.0 * 0.8) * GroundReflectivity, 1e-12);
	EXPECT_NEAR(light.On({1, 0, 0}).z, (light.sky.z + light.ground.z) * 0.5, 1e-12);
	auto cube = light.Cube();
	EXPECT_FLOAT_EQ(cube[4].z, 0.4f);
	EXPECT_FLOAT_EQ(cube[0].x, cube[3].x);
}

TEST(SkyLight, DarkensAsTheSunGoesDown)
{
	double last = 1e9;
	for (double height : {0.5, 0.2, 0.0, -0.05, -0.1})
	{
		auto light = SkyLightOf(Ambient, High, {0.9, 0.0, height}, {});
		EXPECT_LT(light.sky.y, last);
		last = light.sky.y;
	}
	EXPECT_NEAR(SkyLightOf(Ambient, High, {0.0, 0.0, -1.0}, {}).sky.y, 0.3 * 0.1, 1e-9);
}
