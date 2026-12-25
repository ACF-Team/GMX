#include "gmx/world/heavens.h"
#include "gmx/world/sky_cube.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

using gmx::math::Vector3d;
using namespace gmx;

namespace
{
	template <class T>
	T At(const std::vector<std::uint8_t>& bytes, std::size_t at)
	{
		T value;
		std::memcpy(&value, bytes.data() + at, sizeof(value));
		return value;
	}
}

TEST(SkyCube, SidesFaceTheirWays)
{
	// red along +x, green along +y, blue along +z
	const auto vtf = world::CubemapVtf([](const Vector3d& way) { return Vector3d{way.x > 0.9 ? 1.0 : 0.0, way.y > 0.9 ? 1.0 : 0.0, way.z > 0.9 ? 1.0 : 0.0}; }, 4, false);
	ASSERT_EQ(std::memcmp(vtf.data(), "VTF\0", 4), 0);
	EXPECT_EQ(At<std::uint16_t>(vtf, 16), 4);
	EXPECT_EQ(vtf[56], 3);
	// seven of each of 1, 4 and 16 texels
	ASSERT_EQ(vtf.size(), 88u + 7u * (1 + 4 + 16) * 4u);
	// a texel in the middle of each side of the largest mip, BGRA
	const std::size_t first = 88 + 7 * (1 + 4) * 4;
	auto texel = [&](int side) { return At<std::uint32_t>(vtf, first + static_cast<std::size_t>(side * 16 + 5) * 4); };
	EXPECT_EQ(texel(0), 0xffff0000u);
	EXPECT_EQ(texel(2), 0xff00ff00u);
	EXPECT_EQ(texel(4), 0xff0000ffu);
	for (int side : {1, 3, 5})
		EXPECT_EQ(texel(side), 0xff000000u);
}

TEST(SkyCube, HalfFloats)
{
	const auto vtf = world::CubemapVtf([](const Vector3d&) { return Vector3d{0.5, 1.0, 2.0}; }, 2, true);
	ASSERT_EQ(vtf.size(), 88u + 7u * (1 + 4) * 8u);
	EXPECT_EQ(At<std::uint16_t>(vtf, 88), 0x3800);
	EXPECT_EQ(At<std::uint16_t>(vtf, 90), 0x3c00);
	EXPECT_EQ(At<std::uint16_t>(vtf, 92), 0x4000);
}

TEST(SkyCube, EarthsAirIsBlueOverItsGround)
{
	world::Heavens heavens;
	EXPECT_FALSE(world::AirColour(heavens));
	heavens.atmospheres.push_back(world::EarthAtmosphere(world::UsualUnitsPerMetre));
	EXPECT_FALSE(world::AirColour(heavens));
	heavens.stars.push_back({.direction = math::Normalized(Vector3d{1.0, 0.0, 1.0}), .light = {3.0, 3.0, 3.0}});
	const auto colour = world::AirColour(heavens);
	ASSERT_TRUE(colour);
	const auto up = (*colour)({-0.3, 0.0, 1.0}), ground = (*colour)({0.0, 0.3, -1.0});
	EXPECT_GT(up.z, up.x * 1.5);
	EXPECT_GT(ground.x, ground.z);
	for (const auto& seen : {up, ground})
	{
		EXPECT_GT(seen.y, 0.01);
		EXPECT_LT(seen.y, 1.0);
	}
}

TEST(SkyCube, GroundIsAsDarkAsTheGameDrawsIt)
{
	world::Heavens heavens;
	heavens.atmospheres.push_back(world::EarthAtmosphere(world::UsualUnitsPerMetre));
	// light_environment's "255 238 210 420", 50 degrees up
	heavens.stars.push_back({.direction = {0.4545, 0.4545, 0.766}, .light = {1.647, 1.415, 1.074}});
	const auto colour = world::AirColour(heavens);
	ASSERT_TRUE(colour);
	const auto ground = (*colour)({0.0, 0.0, -1.0});
	EXPECT_GT(ground.y, 0.05);
	EXPECT_LT(ground.y, 0.25);
}

TEST(SkyCube, SkyboxSidesGoWhereTheEngineHasThem)
{
	// a white +x side
	world::SkyboxSides sides;
	world::Texture white{.width = 4, .height = 4, .format = world::TexelFormat::Bgra8, .mips = {std::vector<std::uint8_t>(64, 255)}};
	sides[0] = white;
	const auto colour = world::SkyboxColour(sides);
	EXPECT_NEAR(colour({1.0, 0.2, 0.1}).y, 1.0, 1e-3);
	EXPECT_EQ(colour({-1.0, 0.2, 0.1}).y, 0.0);
	EXPECT_EQ(colour({0.0, 0.0, 1.0}).y, 0.0);
}
