#include "gmx/liquid/river.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
	using gmx::liquid::River;
	using gmx::liquid::RiverOf;
	using gmx::liquid::RiverPoint;
	using gmx::liquid::RiverSettings;
}

TEST(LiquidRiver, FlowsDownWhicheverWayItsDrawn)
{
	const std::vector<RiverPoint> down{{0, 0, 500}, {4000, 0, 300}, {9000, 3000, 0}}, up{down.rbegin(), down.rend()};
	const River a = RiverOf(down, {}), b = RiverOf(up, {});
	ASSERT_GT(a.rows.size(), 30u);
	ASSERT_EQ(a.rows.size(), b.rows.size());
	EXPECT_EQ(a.up, -1);
	for (std::size_t i = 0; i < a.rows.size(); ++i)
	{
		EXPECT_EQ(b.rows.front().z, 500.0);
		EXPECT_TRUE(i == 0 || (a.rows[i].z < a.rows[i - 1].z && a.rows[i].along - a.rows[i - 1].along <= 256.0));
	}
	// as drawn
	const River c = RiverOf(up, {.downstream = false});
	EXPECT_EQ(c.rows.front().z, 0.0);
	EXPECT_EQ(c.up, 0);
	EXPECT_NEAR(std::cos(c.rows.back().turn), -1.0, 1e-9);
	// a level one goes the way it's drawn
	EXPECT_EQ(RiverOf({{5, 0, 0}, {900, 0, 0}}, {}).rows.front().x, 5.0);
}

TEST(LiquidRiver, TheSameWaterGoesThroughEverywhere)
{
	const River river = RiverOf({{0, 0, 200}, {4000, 0, 160}, {5000, 0, 150, 0.5}, {9000, 0, 60, 0.5}, {10000, 0, 50, 2}, {15000, 0, 0, 2}}, {.width = 300, .depth = 100});
	double narrow = 0.0, wide = 1e9;
	for (const auto& row : river.rows)
	{
		EXPECT_NEAR(row.width * row.depth * row.speed, 300.0 * 100.0, 300.0) << row.along;
		if (row.x > 5500 && row.x < 8500)
			narrow = std::max(narrow, row.speed);
		if (row.x > 11000)
			wide = std::min(wide, row.speed);
	}
	EXPECT_GT(narrow, 1.5);
	EXPECT_LT(wide, 0.8);
}

TEST(LiquidRiver, FallsHaveNothingBetween)
{
	// over an edge that's rounded, down to a ledge, and down again
	const River river = RiverOf({{0, 0, 1000}, {2000, 0, 980}, {2030, 0, 940}, {2050, 0, 800}, {2060, 100, 600}, {2300, 100, 590}, {2310, 100, 300}, {5000, 100, 250}}, {});
	std::vector<std::size_t> drops;
	for (std::size_t i = 0; i < river.rows.size(); ++i)
	{
		if (river.rows[i].drop)
			drops.push_back(i);
	}
	ASSERT_EQ(drops.size(), 2u);
	const auto &lip = river.rows[drops[0]], &ledge = river.rows[drops[0] + 1], &foot = river.rows[drops[1] + 1];
	EXPECT_EQ(lip.x, 2000.0);
	EXPECT_NEAR(lip.turn, 0.0, 1e-9);
	EXPECT_EQ(ledge.z, 600.0);
	EXPECT_NEAR(ledge.turn, 0.0, 1e-9);
	EXPECT_EQ(foot.z, 300.0);
	EXPECT_NEAR(foot.turn, 0.0, 1e-9);
	EXPECT_EQ(river.up, -1);
}

TEST(LiquidRiver, BendsStayAsWide)
{
	const River river = RiverOf({{0, 0, 0}, {1000, 0, 0}, {1000, 1000, 0}}, {.width = 100});
	const auto corner = std::ranges::find_if(river.rows, [](const auto& row) { return row.x == 1000.0 && row.y == 0.0; });
	ASSERT_NE(corner, river.rows.end());
	EXPECT_NEAR(corner->turn, std::atan(1.0), 1e-9);
	EXPECT_NEAR(corner->width, 100.0 * std::sqrt(2.0), 1.5);
}

TEST(LiquidRiver, NothingFromNothing)
{
	EXPECT_TRUE(RiverOf({}, {}).rows.empty());
	EXPECT_TRUE(RiverOf({{1, 2, 3}, {1, 2, 3}}, {}).rows.empty());
	// straight down
	const River fall = RiverOf({{0, 0, 500}, {0, 0, 0}}, {});
	ASSERT_EQ(fall.rows.size(), 2u);
	EXPECT_TRUE(fall.rows[0].drop);
	for (const auto& row : fall.rows)
		EXPECT_TRUE(std::isfinite(row.turn) && std::isfinite(row.depth) && std::isfinite(row.speed));
}
