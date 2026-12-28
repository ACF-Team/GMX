#include "gmx/level/cell_grid.h"

#include <gtest/gtest.h>

#include <random>
#include <set>

namespace
{
	struct Cell
	{
		std::uint64_t key;
	};

	std::uint64_t KeyOf(std::int64_t x, std::int64_t y)
	{
		return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
	}

	/// Every cell that's there and thousands that aren't, in and around a box. How much the grid takes
	std::size_t Check(const std::set<std::uint64_t>& keys, int low, int high)
	{
		std::vector<Cell> cells;
		for (auto key : keys)
			cells.push_back({key});
		gmx::level::CellGrid grid;
		grid.Index(cells);
		for (const auto& cell : cells)
			EXPECT_EQ(grid.Find(cells, static_cast<std::int32_t>(cell.key >> 32), static_cast<std::int32_t>(cell.key)), &cell);
		std::mt19937 random(4);
		std::uniform_int_distribution<int> any(low - 30, high + 30);
		for (int i = 0; i < 20000; ++i)
		{
			const int x = any(random), y = any(random);
			const auto* found = grid.Find(cells, x, y);
			EXPECT_EQ(found != nullptr, keys.contains(KeyOf(x, y))) << x << " " << y;
			if (found)
				EXPECT_EQ(found->key, KeyOf(x, y));
		}
		// far outside, where 32 bits come round again
		EXPECT_EQ(grid.Find(cells, (std::int64_t{1} << 32) + low, low), nullptr);
		return grid.Bytes();
	}
}

TEST(CellGrid, FindsEachCellAndNothingElse)
{
	gmx::level::CellGrid none;
	std::vector<Cell> empty;
	EXPECT_EQ(none.Find(empty, 0, 0), nullptr);
	none.Index(empty);
	EXPECT_EQ(none.Find(empty, 0, 0), nullptr);

	std::mt19937 random(2);
	// on both sides of 0, on one, and on the other
	for (auto [low, high] : {std::pair{-70, 90}, {5, 200}, {-300, -20}, {0, 63}, {-64, 0}})
	{
		std::set<std::uint64_t> keys;
		for (int i = 0; i < 4000; ++i)
			keys.insert(KeyOf(std::uniform_int_distribution<int>(low, high)(random), std::uniform_int_distribution<int>(low, high)(random)));
		EXPECT_GT(Check(keys, low, high), 0u);
	}
}

TEST(CellGrid, CellsFarApartAreSearchedFor)
{
	std::set<std::uint64_t> keys;
	std::mt19937 random(3);
	for (int i = 0; i < 500; ++i)
		keys.insert(KeyOf(static_cast<std::int32_t>(random()), static_cast<std::int32_t>(random())));
	keys.insert(KeyOf(0, 0));
	keys.insert(KeyOf(2147483647, -2147483647 - 1));
	EXPECT_EQ(Check(keys, -100, 100), 0u);
}
