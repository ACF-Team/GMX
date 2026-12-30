#include "gmx/liquid/area.h"

#include <gtest/gtest.h>

#include <cmath>
#include <random>

using gmx::liquid::Area;

namespace
{
	double AreaOf(const gmx::liquid::Piece& piece)
	{
		double area = 0.0;
		for (std::size_t i = 0; i < 4; ++i)
		{
			const auto &a = piece[i], &b = piece[(i + 1) % 4];
			area += (a[0] - piece[0][0]) * (b[1] - piece[0][1]) - (b[0] - piece[0][0]) * (a[1] - piece[0][1]);
		}
		return area * 0.5;
	}

	double AreaOf(const std::vector<gmx::liquid::Piece>& pieces)
	{
		double area = 0.0;
		for (const auto& piece : pieces)
		{
			EXPECT_GE(AreaOf(piece), 0.0) << "clockwise";
			area += AreaOf(piece);
		}
		return area;
	}

	Area::Ring Circle(double x, double y, double radius, int corners)
	{
		Area::Ring ring;
		for (int i = 0; i < corners; ++i)
		{
			const double turn = 6.283185307179586 * i / corners;
			ring.push_back({x + radius * std::cos(turn), y + radius * std::sin(turn)});
		}
		return ring;
	}
}

TEST(LiquidArea, ARectangleIsAllOfIt)
{
	gmxmap::Sea sea{};
	sea.areaMin[0] = sea.areaMin[1] = -1000.0;
	sea.areaMax[0] = sea.areaMax[1] = 1000.0;
	const Area area(sea);
	EXPECT_TRUE(area.Inside(999.0, -999.0));
	EXPECT_FALSE(area.Inside(1001.0, 0.0));
	EXPECT_EQ(area.Over(-10, -10, 10, 10), Area::Cover::All);
	EXPECT_EQ(area.Over(990, -10, 1010, 10), Area::Cover::Some);
	EXPECT_EQ(area.Over(1010, -10, 1020, 10), Area::Cover::None);
	EXPECT_DOUBLE_EQ(AreaOf(area.In(900, 900, 1100, 1100)), 100.0 * 100.0);
}

TEST(LiquidArea, IslandsAreLeftOut)
{
	const Area area({}, {Circle(5e6, -3e6, 4000, 400), Circle(5e6 + 500, -3e6, 1000, 90), Circle(5e6 + 500, -3e6, 200, 30)});
	EXPECT_FALSE(area.Whole());
	EXPECT_TRUE(area.Inside(5e6 - 3000, -3e6));
	EXPECT_FALSE(area.Inside(5e6 + 1200, -3e6)) << "the island";
	EXPECT_TRUE(area.Inside(5e6 + 500, -3e6)) << "a pond on it";
	EXPECT_FALSE(area.Inside(5e6 + 4001, -3e6));
	EXPECT_NEAR(area.areaMax[0], 5e6 + 4000, 1e-6);
	EXPECT_EQ(area.Over(5e6 - 3000, -3e6 - 100, 5e6 - 2800, -3e6 + 100), Area::Cover::All);
	EXPECT_EQ(area.Over(5e6 + 1100, -3e6 - 50, 5e6 + 1200, -3e6 + 50), Area::Cover::None);
	EXPECT_EQ(area.Over(5e6 - 4100, -3e6 - 100, 5e6 - 3900, -3e6 + 100), Area::Cover::Some);
}

TEST(LiquidArea, PiecesCoverWhatsInside)
{
	const auto lake = Circle(300, 200, 5000, 257), island = Circle(-900, 400, 700, 31);
	const Area area({}, {lake, island});
	const double circle = 0.5 * 257 * 5000.0 * 5000.0 * std::sin(6.283185307179586 / 257) - 0.5 * 31 * 700.0 * 700.0 * std::sin(6.283185307179586 / 31);
	EXPECT_NEAR(AreaOf(area.In(-1e5, -1e5, 1e5, 1e5)), circle, circle * 1e-9);
	// cut into squares it's the same, and a place is in a piece when it's inside
	double whole = 0.0;
	std::mt19937 random(7);
	for (int y = -6; y < 6; ++y)
	{
		for (int x = -6; x < 6; ++x)
		{
			const double x0 = x * 1000.0, y0 = y * 1000.0;
			const auto pieces = area.In(x0, y0, x0 + 1000, y0 + 1000);
			whole += AreaOf(pieces);
			for (int n = 0; n < 40; ++n)
			{
				const double px = x0 + std::uniform_real_distribution(0.0, 1000.0)(random), py = y0 + std::uniform_real_distribution(0.0, 1000.0)(random);
				int in = 0;
				for (const auto& piece : pieces)
				{
					bool inside = true;
					for (std::size_t i = 0; i < 4; ++i)
					{
						const auto &a = piece[i], &b = piece[(i + 1) % 4];
						inside = inside && (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]) >= 0.0;
					}
					in += inside;
				}
				EXPECT_EQ(in, area.Inside(px, py) ? 1 : 0) << px << " " << py;
			}
		}
	}
	EXPECT_NEAR(whole, circle, circle * 1e-9);
}

TEST(LiquidArea, OddOutlinesDoNoHarm)
{
	EXPECT_FALSE(Area({}, {}).Inside(0, 0));
	EXPECT_TRUE(Area({}, {}).In(-10, -10, 10, 10).empty());
	EXPECT_TRUE(Area({}, {{{0, 0}, {100, 0}}}).In(-10, -10, 110, 10).empty()) << "a line";
	// one that crosses itself is two triangles
	const Area bow({}, {{{0, 0}, {100, 100}, {100, 0}, {0, 100}}});
	EXPECT_NEAR(AreaOf(bow.In(-10, -10, 110, 110)), 2 * 0.5 * 100 * 50, 1e-6);
	EXPECT_TRUE(bow.Inside(10, 50));
	EXPECT_FALSE(bow.Inside(50, 10));
}

TEST(LiquidArea, ManyAreFoundByTheirPlace)
{
	std::vector<gmx::liquid::Area> areas;
	std::mt19937 random(5);
	std::uniform_real_distribution<double> place(-400000.0, 400000.0), size(10.0, 30000.0);
	for (int i = 0; i < 500; ++i)
	{
		gmxmap::Sea sea{};
		sea.areaMin[0] = place(random);
		sea.areaMin[1] = place(random);
		sea.areaMax[0] = sea.areaMin[0] + size(random);
		sea.areaMax[1] = sea.areaMin[1] + size(random);
		areas.emplace_back(sea);
	}
	// a sea over all of it
	gmxmap::Sea wide{};
	wide.areaMin[0] = wide.areaMin[1] = -1e8;
	wide.areaMax[0] = wide.areaMax[1] = 1e8;
	areas.emplace_back(wide);
	gmx::liquid::AreaCells cells;
	cells.Make(areas);
	for (int i = 0; i < 2000; ++i)
	{
		const double x0 = place(random), y0 = place(random), wideX = i % 3 ? 0.0 : size(random) * (i % 7 ? 1.0 : 20.0), x1 = x0 + wideX, y1 = y0 + wideX * 0.5;
		std::vector<std::uint32_t> found, there;
		cells.Near(x0, y0, x1, y1, [&](std::uint32_t index) { found.push_back(index); });
		for (std::uint32_t index = 0; index < areas.size(); ++index)
		{
			const auto& a = areas[index];
			if (a.areaMin[0] <= x1 && a.areaMax[0] >= x0 && a.areaMin[1] <= y1 && a.areaMax[1] >= y0)
				there.push_back(index);
		}
		ASSERT_EQ(found, there) << i;
	}
}
