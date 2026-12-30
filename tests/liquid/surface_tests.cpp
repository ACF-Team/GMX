#include "gmx/liquid/surface.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <random>

namespace
{
	using gmx::liquid::Place;
	using gmx::liquid::Surface;
	using gmx::liquid::Surfaces;

	/// A strip along x from from to to, 200 wide round y 5000, 1 down in 10
	gmx::recipe::LiquidSurface Strip(double from, double to, int parts)
	{
		gmx::recipe::LiquidSurface made;
		for (int i = 0; i <= parts; ++i)
		{
			const double x = from + (to - from) * i / parts;
			for (double y : {4900.0, 5100.0})
				made.corners.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(2000.0 - x * 0.1), 50.0f, {100.0f, static_cast<float>(x * 0.01)}, 0.0f, 0.0});
			if (i == 0)
				continue;
			const auto at = static_cast<std::uint32_t>(i * 2);
			made.triangles.push_back({{at - 2, at, at + 1}, 3, gmx::recipe::NoLiquid, 0});
			made.triangles.push_back({{at - 2, at + 1, at - 1}, 3, gmx::recipe::NoLiquid, 0});
		}
		return made;
	}
}

TEST(LiquidSurface, KnowsItsPlaces)
{
	// a long way out, and past its own square's end
	constexpr double X = 16384.0 * 400000, Y = -16384.0 * 300000, Z = 9000.0;
	Surfaces all;
	all.Add(400000, -300000, std::make_shared<Surface>(std::array{X, Y, Z}, Strip(100, 16700, 60)));
	std::mt19937 random(3);
	std::uniform_real_distribution<double> along(-500.0, 17500.0), across(4700.0, 5300.0);
	int hits = 0;
	for (int i = 0; i < 20000; ++i)
	{
		const double x = std::round(along(random) * 8) / 8 + 0.0625, y = std::round(across(random) * 8) / 8 + 0.0625;
		Place place{};
		const bool in = x > 100 && x < 16700 && y > 4900 && y < 5100;
		ASSERT_EQ(all.At(X + x, Y + y, Z, place), in) << x << " " << y;
		if (!in)
			continue;
		++hits;
		ASSERT_NEAR(place.surface, Z + 2000.0 - x * 0.1, 0.01);
		ASSERT_NEAR(place.slope[0], -0.1, 1e-4);
		ASSERT_NEAR(place.slope[1], 0.0, 1e-4);
		ASSERT_NEAR(place.flow[1], x * 0.01, 1e-3);
		ASSERT_EQ(place.depth, 50.0);
		ASSERT_EQ(place.body, 3u);
	}
	EXPECT_GT(hits, 1000);
}

TEST(LiquidSurface, TheNearestOfTwoOverEachOther)
{
	Surfaces all;
	all.Add(0, 0, std::make_shared<Surface>(std::array{0.0, 0.0, 0.0}, Strip(0, 4000, 9)));
	all.Add(0, 0, std::make_shared<Surface>(std::array{0.0, 0.0, 3000.0}, Strip(0, 4000, 9)));
	Place place{};
	ASSERT_TRUE(all.At(1000, 5000, 1000, place));
	EXPECT_NEAR(place.surface, 1900.0, 0.01);
	ASSERT_TRUE(all.At(1000, 5000, 9000, place));
	EXPECT_NEAR(place.surface, 4900.0, 0.01);
}

TEST(LiquidSurface, NearFindsWhatReachesIn)
{
	const Surface surface({0, 0, 0}, Strip(0, 16000, 40));
	std::vector<std::uint32_t> triangles;
	surface.Near(790, 4950, 810, 5050, triangles);
	// two parts of 400 meet there
	EXPECT_EQ(triangles.size(), 4u);
	surface.Near(-1e9, -1e9, 1e9, 1e9, triangles);
	EXPECT_EQ(triangles.size(), 80u);
	surface.Near(0, 5200, 16000, 6000, triangles);
	EXPECT_TRUE(triangles.empty());

	Surfaces all;
	for (int n = 0; n < 50; ++n)
		all.Add(n, 0, std::make_shared<Surface>(std::array{n * 16384.0, 0.0, 0.0}, Strip(0, 16500, 40)));
	int found = 0;
	const double far = std::numeric_limits<double>::infinity();
	all.Near({{5 * 16384.0 + 10, 5000, -far}, {5 * 16384.0 + 20, 5001, far}}, [&](const Surface&) { ++found; });
	EXPECT_EQ(found, 2);
	found = 0;
	all.Near({{-far, 5000, -far}, {far, 5001, far}}, [&](const Surface&) { ++found; });
	EXPECT_EQ(found, 50);
}

TEST(LiquidSurface, NothingInNothing)
{
	Surfaces all;
	Place place{};
	EXPECT_FALSE(all.At(0, 0, 0, place));
	all.Add(0, 0, std::make_shared<Surface>(std::array{0.0, 0.0, 0.0}, gmx::recipe::LiquidSurface{}));
	EXPECT_FALSE(all.At(0, 0, 0, place));
}
