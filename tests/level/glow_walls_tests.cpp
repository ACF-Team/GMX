#include "gmx/level/glow_walls.h"

#include "gmx/math/half.h"

#include "gmxmap.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace gmx::level;

namespace
{
	constexpr std::uint32_t Wall = 0, Shop = 1, Flat = 2, Plain = 3;
	const std::vector<GlowSurface> Surfaces = {{5, 512.0f, 256.0f, true, false}, {6, 128.0f, 128.0f, true, false}, {0, 1.0f, 1.0f, false, true}, {}};

	struct Corner
	{
		float x, y, z, u = 0.0f, v = 0.0f;
	};

	void AddFace(BuiltSweeps& built, std::uint32_t material, std::array<float, 3> normal, const std::vector<Corner>& corners, std::uint32_t colour = 0xFFFFFFFFu)
	{
		if (built.parts.empty() || built.parts.back().material != material)
			built.parts.push_back({material, false, {}});
		const auto first = static_cast<std::uint32_t>(built.vertices.size());
		for (const auto& c : corners)
			built.vertices.push_back({{c.x, c.y, c.z}, gmxmap::PackNormal(normal[0], normal[1], normal[2]), {c.u, c.v}, colour});
		for (std::uint32_t k = 1; k + 1 < corners.size(); ++k)
		{
			for (auto i : {0u, k, k + 1})
				built.parts.back().indices.push_back(first + i);
		}
	}

	/// Facing south, from x0 to x1
	void AddWall(BuiltSweeps& built, std::uint32_t material, float x0, float x1, float low, float high, float u1, float v1, std::uint32_t number)
	{
		AddFace(built, material, {0.0f, -1.0f, 0.0f}, {{x0, 0, high, 0, 0}, {x1, 0, high, u1, 0}, {x1, 0, low, u1, v1}, {x0, 0, low, 0, v1}}, number << 24 | 0xFFFFFFu);
	}

	/// building.lua's texel for one that glows like Wall
	void AddBox(BuiltSweeps& built, float x, float y, float turn, float halfLong, float halfShort, float low, float high, float share)
	{
		const float c = std::cos(turn), s = std::sin(turn);
		auto at = [&](float along, float across, float z) { return Corner{x + c * along - s * across, y + s * along + c * across, z, 1.0f, share}; };
		const std::array<std::array<float, 4>, 4> sides = {{{-1, -1, 1, -1}, {1, 1, -1, 1}, {1, -1, 1, 1}, {-1, 1, -1, -1}}};
		for (const auto& side : sides)
		{
			const auto a = at(side[0] * halfLong, side[1] * halfShort, high), b = at(side[2] * halfLong, side[3] * halfShort, high);
			const float length = std::hypot(b.x - a.x, b.y - a.y);
			auto lower = [&](Corner corner) { corner.z = low; return corner; };
			AddFace(built, Flat, {(b.y - a.y) / length, (a.x - b.x) / length, 0.0f}, {a, b, lower(b), lower(a)}, 0x00FFFFFFu);
		}
		AddFace(built, Flat, {0, 0, 1}, {at(-halfLong, halfShort, high), at(halfLong, halfShort, high), at(halfLong, -halfShort, high), at(-halfLong, -halfShort, high)});
	}
}

TEST(GlowWalls, AWallIsALineWithHeights)
{
	BuiltSweeps built;
	AddWall(built, Wall, 100, 900, 40, 340, 1024, 512, 77);
	const auto walls = GlowWallsOf(built, Surfaces);
	ASSERT_EQ(walls.size(), 1u);
	const auto& wall = walls[0];
	// its outer side, south, is on the right
	EXPECT_FLOAT_EQ(wall.from[0], 100.0f);
	EXPECT_FLOAT_EQ(wall.to[0], 900.0f);
	EXPECT_FLOAT_EQ(wall.low, 40.0f);
	EXPECT_FLOAT_EQ(wall.high, 340.0f);
	EXPECT_FLOAT_EQ(wall.foot, 40.0f);
	EXPECT_FLOAT_EQ(wall.texel[0], 0.0f);
	EXPECT_FLOAT_EQ(wall.texel[1], 2.0f);
	EXPECT_FLOAT_EQ(wall.texel[2], 0.0f);
	EXPECT_FLOAT_EQ(wall.texel[3], 2.0f);
	EXPECT_EQ(wall.what, 5u | 77u << 8);
}

TEST(GlowWalls, StoreysStandOnWhatIsUnderThem)
{
	BuiltSweeps built;
	AddWall(built, Plain, 0, 800, 0, 30, 1, 1, 0);
	AddWall(built, Shop, 0, 800, 30, 230, 128, 128, 3);
	AddWall(built, Wall, 0, 800, 230, 900, 512, 256, 3);
	// on the roof of something lower beside it
	AddWall(built, Wall, 1200, 1500, 500, 700, 512, 256, 4);
	const auto walls = GlowWallsOf(built, Surfaces);
	ASSERT_EQ(walls.size(), 3u);
	for (const auto& wall : walls)
		EXPECT_FLOAT_EQ(wall.foot, 0.0f);
}

TEST(GlowWalls, WhatDoesNotLightOrIsFlatIsLeftOut)
{
	BuiltSweeps built;
	AddWall(built, Plain, 0, 800, 0, 300, 512, 256, 1);
	AddFace(built, Wall, {0, 0, 1}, {{0, 0, 10}, {100, 0, 10}, {100, 100, 10}, {0, 100, 10}});
	// one without windows
	AddFace(built, Wall, {0, -1, 0}, {{0, 0, 300, 2, 2}, {90, 0, 300, 2, 2}, {90, 0, 0, 2, 2}, {0, 0, 0, 2, 2}});
	EXPECT_TRUE(GlowWallsOf(built, Surfaces).empty());
}

TEST(GlowWalls, ABoxIsOne)
{
	BuiltSweeps built;
	AddBox(built, 2000, 3000, 0.5f, 600, 250, 10, 410, 0.75f);
	AddBox(built, -500, 100, 1.2f, 300, 300, 20, 220, 0.5f);
	const auto walls = GlowWallsOf(built, Surfaces);
	ASSERT_EQ(walls.size(), 2u);
	const auto& box = walls[0];
	EXPECT_NEAR(box.from[0], 2000.0f, 0.1f);
	EXPECT_NEAR(box.from[1], 3000.0f, 0.1f);
	EXPECT_NEAR(box.to[0], 600.0f, 0.1f);
	EXPECT_NEAR(box.to[1], 250.0f, 0.1f);
	EXPECT_NEAR(box.low, 10.0f, 0.1f);
	EXPECT_NEAR(box.high, 410.0f, 0.1f);
	EXPECT_NEAR(box.texel[0], 0.75f, 1e-4f);
	EXPECT_NEAR(box.texel[1], 0.0f, 1e-4f);
	EXPECT_NEAR(box.texel[2], 0.5f, 1e-3f);
	EXPECT_EQ(box.what, GlowWallBox | 5u);
	EXPECT_NEAR(walls[1].texel[0], 0.5f, 1e-4f);
}

TEST(GlowWalls, ABoxWithSharedCornersIsOne)
{
	// building.lua's tiny
	BuiltSweeps built;
	built.parts.push_back({Flat, false, {}});
	for (int box = 0; box < 3; ++box)
	{
		const float c = std::cos(0.3f * static_cast<float>(box)), s = std::sin(0.3f * static_cast<float>(box)), x = 1000.0f * static_cast<float>(box);
		const auto first = static_cast<std::uint32_t>(built.vertices.size());
		for (int ring = 0; ring < 3; ++ring)
		{
			for (int k = 0; k < 4; ++k)
			{
				const float sx = k == 1 || k == 2 ? 1.0f : -1.0f, sy = k >= 2 ? 1.0f : -1.0f, px = sx * 220.0f, py = sy * 130.0f;
				const float nx = (c * sx - s * sy) * 0.7071068f, ny = (s * sx + c * sy) * 0.7071068f;
				built.vertices.push_back({{x + c * px - s * py, s * px + c * py, ring == 0 ? 0.0f : 180.0f}, ring == 2 ? gmxmap::PackNormal(0, 0, 1) : gmxmap::PackNormal(nx, ny, 0),
					{ring == 2 ? 0.0f : 1.0f, ring == 2 ? 0.0f : 1.0f}, 0x00FFFFFFu});
			}
		}
		auto& indices = built.parts.back().indices;
		for (std::uint32_t k = 0; k < 4; ++k)
		{
			const auto after = (k + 1) % 4;
			for (auto i : {4 + k, 4 + after, after, 4 + k, after, k})
				indices.push_back(first + i);
		}
		for (auto i : {11u, 10u, 9u, 11u, 9u, 8u})
			indices.push_back(first + i);
	}
	const auto walls = GlowWallsOf(built, Surfaces);
	ASSERT_EQ(walls.size(), 3u);
	for (const auto& box : walls)
	{
		EXPECT_NEAR(box.to[0], 220.0f, 0.1f);
		EXPECT_NEAR(box.to[1], 130.0f, 0.1f);
		EXPECT_NEAR(box.texel[0], 1.0f, 1e-3f);
	}
}

TEST(GlowWalls, PacksInHalves)
{
	GlowWall wall;
	wall.from[0] = 12345.5f;
	wall.to[0] = 12845.5f;
	wall.high = 640.0f;
	wall.texel[3] = 7.5f;
	wall.what = 9;
	const auto packed = Packed(wall);
	EXPECT_FLOAT_EQ(packed.from[0], 12345.5f);
	EXPECT_FLOAT_EQ(gmx::math::FromHalf(packed.rest[0]), 500.0f);
	EXPECT_FLOAT_EQ(gmx::math::FromHalf(packed.rest[3]), 640.0f);
	EXPECT_FLOAT_EQ(gmx::math::FromHalf(packed.rest[8]), 7.5f);
	EXPECT_EQ(packed.what, 9u);
	for (float value : {0.0f, 1.0f, -0.5f, 65504.0f, 6.0e-5f, 1234.0f, 0.333251953125f})
		EXPECT_NEAR(gmx::math::FromHalf(gmx::math::ToHalf(value)), value, std::abs(value) * 0.0005f + 6e-8f) << value;
	EXPECT_FLOAT_EQ(gmx::math::FromHalf(gmx::math::ToHalf(1e9f)), 65504.0f);
}
