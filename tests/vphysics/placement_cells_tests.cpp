#include "gmx/vphysics/placement_cells.h"

#include <gtest/gtest.h>

#include <random>
#include <set>
#include <unordered_set>

using namespace gmx;

namespace
{
	std::set<std::uint32_t> At(const PlacementCells& cells, CellKey key)
	{
		std::set<std::uint32_t> found;
		cells.AnyAt(key, [&](std::uint32_t index) {
			EXPECT_TRUE(found.insert(index).second);
			return false;
		});
		return found;
	}
}

TEST(PlacementCells, FindsWhatReachesIntoACell)
{
	std::mt19937 random(5);
	std::vector<CellRange> ranges;
	PlacementCells cells;
	for (std::uint32_t i = 0; i < 400; ++i)
	{
		int size = 1 << (random() % 9);
		CellKey low{static_cast<int>(random() % 600) - 300, static_cast<int>(random() % 600) - 300};
		ranges.push_back({low, {low.x + static_cast<int>(random() % size), low.y + static_cast<int>(random() % size)}});
		cells.Add(i, ranges.back());
	}
	EXPECT_LE(cells.CellCount(), 400u * 4u);
	for (int n = 0; n < 2000; ++n)
	{
		CellKey key{static_cast<int>(random() % 900) - 450, static_cast<int>(random() % 900) - 450};
		std::set<std::uint32_t> expected;
		for (std::uint32_t i = 0; i < ranges.size(); ++i)
		{
			if (ranges[i].Contains(key))
				expected.insert(i);
		}
		EXPECT_EQ(At(cells, key), expected);
	}
}

TEST(PlacementCells, OneFarWiderThanACellIsInAFew)
{
	PlacementCells cells;
	cells.Add(7, {{-5000, -5000}, {5000, 5000}});
	EXPECT_LE(cells.CellCount(), 4u);
	EXPECT_EQ(At(cells, {4999, -5000}).count(7), 1u);
	EXPECT_TRUE(At(cells, {5001, 0}).empty());
	cells.Clear();
	EXPECT_EQ(cells.CellCount(), 0u);
}

TEST(PlacementCells, RangesFindTheCellsOfASet)
{
	std::unordered_set<CellKey, CellHash> few{{1, 1}, {40, 2}};
	auto any = [](const auto&) { return true; };
	EXPECT_TRUE((CellRange{{0, 0}, {100, 100}}.AnyOf(few, any)));
	EXPECT_TRUE((CellRange{{1, 1}, {1, 1}}.AnyOf(few, any)));
	EXPECT_FALSE((CellRange{{2, 1}, {2, 1}}.AnyOf(few, any)));
	EXPECT_FALSE((CellRange{{2, 3}, {100, 100}}.AnyOf(few, any)));
}
