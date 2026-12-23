#include "gmxmaplib.h"
#include "gmxrecipes.h"
#include "recipe/building_lists.h"

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <string>
#include <vector>

using gmxlists::Kind;
using gmxlists::Rows;

namespace
{
	const std::vector<gmxlists::List> Lists = {
		{"points", {{"x", Kind::Number, 1.0f / 16.0f}, {"y", Kind::Number, 1.0f / 16.0f}, {"w", Kind::Float}}},
		{"pairs", {{"a", Kind::Row, 1.0f, 0}, {"b", Kind::Row, 1.0f, 0}, {"style", Kind::SharedRow, 1.0f, 0}, {"road", Kind::Sweep}, {"none"}}},
	};

	std::vector<Rows> Some()
	{
		std::vector<Rows> rows(2);
		std::mt19937 random(3);
		for (int i = 0; i < 500; ++i)
			rows[0].Add({static_cast<double>(random() % 100000) / 16.0 - 3000.0, i * 0.25, i * 0.5});
		for (int i = 0; i < 300; ++i)
			rows[1].Add({static_cast<double>(i), static_cast<double>(random() % 500), static_cast<double>(random() % 4), 2.0, 0.0});
		return rows;
	}

	gmxlists::Bounds Fits()
	{
		gmxlists::Bounds bounds;
		bounds.shared = {4};
		bounds.sweeps = 3;
		return bounds;
	}
}

TEST(GmxLists, ComeBackAsTheyWere)
{
	const auto rows = Some();
	const auto block = gmxlists::Pack(Lists, rows);
	std::vector<Rows> back;
	ASSERT_TRUE(gmxlists::Unpack(Lists, block.data(), block.size(), Fits(), back));
	for (std::size_t l = 0; l < rows.size(); ++l)
	{
		EXPECT_EQ(rows[l].count, back[l].count);
		EXPECT_EQ(rows[l].values, back[l].values);
	}
	EXPECT_LT(block.size(), 500u * 12 + 300u * 4);
}

TEST(GmxLists, NumbersOutOfBoundsArentTaken)
{
	const auto rows = Some();
	const auto block = gmxlists::Pack(Lists, rows);
	std::vector<Rows> back;
	auto bounds = Fits();
	bounds.shared = {3};
	EXPECT_FALSE(gmxlists::Unpack(Lists, block.data(), block.size(), bounds, back));
	bounds = Fits();
	bounds.sweeps = 2;
	EXPECT_FALSE(gmxlists::Unpack(Lists, block.data(), block.size(), bounds, back));
	bounds = Fits();
	bounds.most = 1000;
	EXPECT_FALSE(gmxlists::Unpack(Lists, block.data(), block.size(), bounds, back));
	for (std::size_t length = 0; length < block.size(); length += 7)
		EXPECT_FALSE(gmxlists::Unpack(Lists, block.data(), length, Fits(), back)) << length;
}

TEST(GmxLists, DamagedOnesNeverGiveWhatCantBe)
{
	const auto block = gmxlists::Pack(Lists, Some());
	std::mt19937 random(9);
	int taken = 0;
	for (int run = 0; run < 20000; ++run)
	{
		auto damaged = block;
		for (int k = 0; k < 3; ++k)
			damaged[random() % (random() % 2 ? 40 : damaged.size())] = static_cast<std::uint8_t>(random());
		std::vector<Rows> back;
		if (!gmxlists::Unpack(Lists, damaged.data(), damaged.size(), Fits(), back))
			continue;
		++taken;
		for (std::uint32_t i = 0; i < back[1].count; ++i)
		{
			const double* row = &back[1].values[i * 5];
			ASSERT_TRUE(row[0] >= 0 && row[0] < back[0].count && row[1] >= 0 && row[1] < back[0].count && row[2] >= 0 && row[2] < 4 && row[3] >= 0 && row[3] < 3);
		}
	}
	EXPECT_GT(taken, 0);
}

TEST(GmxRecipes, ComeBackFromTheirLumps)
{
	std::vector<std::string> strings;
	gmxrecipes::Writer writer(
		[&](const std::string& text) {
			strings.push_back(text);
			return static_cast<std::uint32_t>(strings.size()) - 1;
		},
		3);
	const auto recipe = BuildingRecipe();
	ASSERT_EQ(writer.Add(recipe), 0u);
	std::vector<Rows> rows(3);
	rows[0].Add({5, 6});
	const auto block = gmxlists::Pack(recipe.lists, rows);
	for (const int x : {4, -2, 1})
	{
		gmxmap::RecipeCell cell{};
		cell.index[0] = x;
		writer.AddCell(cell, writer.Compress(block), block.size());
	}
	auto lumps = writer.Take();
	const auto records = gmxmap::RecordsOf<gmxmap::Recipe>(lumps.recipes);
	auto cells = gmxmap::RecordsOf<gmxmap::RecipeCell>(lumps.cells);
	const gmxrecipes::ReadData read = [&](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
		if (offset + length > lumps.data.size())
			return false;
		out.assign(lumps.data.begin() + static_cast<std::ptrdiff_t>(offset), lumps.data.begin() + static_cast<std::ptrdiff_t>(offset + length));
		return true;
	};
	std::vector<gmxrecipes::Recipe> back;
	std::string error;
	ASSERT_TRUE(gmxrecipes::Read(records, lumps.text, lumps.lists, cells, strings, 4, read, back, error)) << error;
	ASSERT_EQ(back.size(), 1u);
	EXPECT_EQ(back[0].text, recipe.text);
	EXPECT_EQ(back[0].sharedRows[0].values, recipe.sharedRows[0].values);
	EXPECT_EQ(back[0].lists[1].columns[1].kind, Kind::SharedRow);
	EXPECT_EQ(cells[0].index[0], -2);
	std::vector<std::uint8_t> again;
	ASSERT_TRUE(gmxrecipes::ReadBlock(read, cells[1].data, cells[1].dataLength, cells[1].dataFull, again));
	EXPECT_EQ(again, block);

	// a material the map hasn't got, lists cut short, squares out of order
	EXPECT_FALSE(gmxrecipes::Read(records, lumps.text, lumps.lists, cells, strings, 3, read, back, error));
	auto lists = lumps.lists;
	lists.pop_back();
	EXPECT_FALSE(gmxrecipes::Read(records, lumps.text, lists, cells, strings, 4, read, back, error));
	std::swap(cells[0], cells[1]);
	EXPECT_FALSE(gmxrecipes::Read(records, lumps.text, lumps.lists, cells, strings, 4, read, back, error));
}
