#include "recipe/build.h"
#include "gmx/world/glow.h"
#include "recipe/building_lists.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace recipe = gmx::recipe;
using namespace gmx::recipe;

namespace
{
	enum Roof
	{
		Flat,
		Gabled,
		Hipped
	};

	using Outline = std::vector<std::pair<double, double>>;
	const Outline Box{{0, 0}, {800, 0}, {800, 400}, {0, 400}};
	/// An L, 800 by 800 less a 400 by 400 corner
	const Outline Ell{{0, 0}, {800, 0}, {800, 400}, {400, 400}, {400, 800}, {0, 800}};

	struct Made
	{
		/// By material: the triangles' area, and that seen from above
		double area[4] = {}, above[4] = {};
		/// The triangles' areas times their normals added up: 0 for a shape without holes
		double open[3] = {};
		double low = 1e30, high = -1e30;
		int wrong = 0, solid = 0;
	};

	Made Measure(const gmxsweep::Cell& cell)
	{
		Made made;
		for (const auto& part : cell.parts)
		{
			for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3)
			{
				const auto &a = cell.vertices[part.indices[t]], &b = cell.vertices[part.indices[t + 1]], &c = cell.vertices[part.indices[t + 2]];
				double u[3], w[3];
				for (int k = 0; k < 3; ++k)
				{
					u[k] = b.position[k] - a.position[k];
					w[k] = c.position[k] - a.position[k];
				}
				// clockwise from the front
				const double n[3] = {-(u[1] * w[2] - u[2] * w[1]) * 0.5, -(u[2] * w[0] - u[0] * w[2]) * 0.5, -(u[0] * w[1] - u[1] * w[0]) * 0.5};
				const double area = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
				made.area[part.material] += area;
				made.above[part.material] += n[2];
				for (int k = 0; k < 3; ++k)
					made.open[k] += n[k];
				float x, y, z;
				gmxmap::UnpackNormal(a.normal, x, y, z);
				made.wrong += n[0] * x + n[1] * y + n[2] * z < -1e-3 * area;
				made.solid += part.collides;
			}
		}
		for (const auto& vertex : cell.vertices)
		{
			made.low = std::min<double>(made.low, vertex.position[2]);
			made.high = std::max<double>(made.high, vertex.position[2]);
		}
		return made;
	}

	gmxsweep::Cell CellOf(const gmxrecipes::Recipe& recipe, const std::vector<gmxlists::Rows>& rows, recipe::Detail detail, double finest = 0.0)
	{
		recipe::Builder builder(recipe, 4);
		gmxsweep::Cell cell;
		std::string error;
		EXPECT_TRUE(builder.Build(gmxlists::Pack(recipe.lists, rows), 0, detail, cell, error, finest)) << error;
		return cell;
	}

	Made MakeOne(const gmxrecipes::Recipe& recipe, const std::vector<gmxlists::Rows>& rows, recipe::Detail detail)
	{
		return Measure(CellOf(recipe, rows, detail));
	}

	std::vector<gmxlists::Rows> RowsOf(const Outline& outline, Roof roof, double floor = 0.0)
	{
		std::vector<gmxlists::Rows> rows(3);
		for (const auto& [x, y] : outline)
			rows[0].Add({x, y});
		rows[1].Add({static_cast<double>(outline.size()), 0, 0, floor, 320, static_cast<double>(roof), 1234});
		return rows;
	}

	Made MakeOne(const Outline& outline, Roof roof, recipe::Detail detail, const gmxrecipes::Recipe& recipe = OneStyle())
	{
		return MakeOne(recipe, RowsOf(outline, roof), detail);
	}

	/// A wall with windows, from its triangles' corners
	struct Wall
	{
		std::uint32_t normal, number;
		float u0, u1;

		auto operator<=>(const Wall&) const = default;
	};

	std::set<Wall> WindowedWalls(const gmxsweep::Cell& cell)
	{
		std::set<Wall> walls;
		for (const auto& part : cell.parts)
		{
			for (std::size_t t = 0; part.material == 0 && t + 2 < part.indices.size(); t += 3)
			{
				const auto &a = cell.vertices[part.indices[t]], &b = cell.vertices[part.indices[t + 1]], &c = cell.vertices[part.indices[t + 2]];
				const auto [low, high] = std::minmax({a.uv[0], b.uv[0], c.uv[0]});
				EXPECT_EQ(a.colour >> 24, b.colour >> 24);
				EXPECT_EQ(a.colour >> 24, c.colour >> 24);
				if (high > low)
					walls.insert({a.normal, a.colour >> 24, low, high});
			}
		}
		return walls;
	}
}

TEST(Building, FlatRoofCoversTheOutline)
{
	const auto box = MakeOne(Box, Flat, recipe::Detail::Plain);
	EXPECT_NEAR(box.above[1], 800.0 * 400.0, 1.0);
	EXPECT_NEAR(box.area[0], 2400.0 * 320.0, 1.0);
	EXPECT_EQ(box.wrong, 0);
	const auto ell = MakeOne(Ell, Flat, recipe::Detail::Plain);
	EXPECT_NEAR(ell.above[1], 800.0 * 800.0 - 400.0 * 400.0, 1.0);
	EXPECT_NEAR(ell.area[0], 3200.0 * 320.0, 1.0);
	EXPECT_EQ(ell.wrong, 0);
	EXPECT_EQ(ell.solid, 0);
}

TEST(Building, PitchedRoofMeetsItsWalls)
{
	for (const auto roof : {Gabled, Hipped})
	{
		for (const auto& outline : {Box, Ell})
		{
			const auto made = MakeOne(outline, roof, recipe::Detail::Plain);
			EXPECT_NEAR(made.above[2], outline.size() == 4 ? 320000.0 : 480000.0, 2.0);
			// closed but for the ground
			EXPECT_NEAR(made.open[0], 0.0, 2.0);
			EXPECT_NEAR(made.open[1], 0.0, 2.0);
			EXPECT_EQ(made.wrong, 0);
			EXPECT_NEAR(made.low, 0.0, 1e-3);
		}
		// half the short side in, at a rise of a half
		EXPECT_NEAR(MakeOne(Box, roof, recipe::Detail::Plain).high, 320.0 + 200.0 * 0.5, 0.5);
	}
}

TEST(Building, ParapetAndEavesOnlyNear)
{
	const auto recipe = OneStyle(40.0, 24.0);
	const auto near = MakeOne(Box, Flat, recipe::Detail::Near, recipe);
	EXPECT_NEAR(near.high, 360.0, 1e-3);
	EXPECT_NEAR(near.above[1], 320000.0, 1.0);
	EXPECT_EQ(near.wrong, 0);
	EXPECT_GT(near.solid, 0);
	const auto eaves = MakeOne(Box, Hipped, recipe::Detail::Near, recipe);
	EXPECT_NEAR(eaves.above[2], 848.0 * 448.0, 2.0);
	EXPECT_EQ(eaves.wrong, 0);
}

TEST(Building, FurtherOffSmallOnesAreBoxesAndBigOnesKeepTheirOutline)
{
	for (const auto roof : {Flat, Hipped})
	{
		const auto small = MakeOne(Box, roof, recipe::Detail::Far);
		EXPECT_NEAR(small.above[3], 320000.0, 1.0);
		EXPECT_EQ(small.area[0], 0.0);
		EXPECT_EQ(small.wrong, 0);
	}
	const auto big = MakeOne({{0, 0}, {2000, 0}, {2000, 400}, {0, 400}}, Flat, recipe::Detail::Far);
	EXPECT_NEAR(big.above[1], 800000.0, 1.0);
	EXPECT_EQ(big.area[3], 0.0);
}

TEST(Building, EachWallHasItsNumberWhateverTheDetail)
{
	const auto rows = RowsOf({{0, 0}, {4000, 0}, {4000, 1600}, {0, 1600}}, Flat);
	const auto near = WindowedWalls(CellOf(OneStyle(), rows, recipe::Detail::Near));
	EXPECT_EQ(near.size(), 4u);
	std::set<std::uint32_t> numbers;
	for (const auto& wall : near)
		numbers.insert(wall.number);
	EXPECT_GT(numbers.size(), 2u);
	EXPECT_EQ(near, WindowedWalls(CellOf(OneStyle(), rows, recipe::Detail::Plain)));
	EXPECT_EQ(near, WindowedWalls(CellOf(OneStyle(), rows, recipe::Detail::Far)));
}

TEST(Building, FarBoxesSayWhatTheirWallsGlowLike)
{
	const auto check = [](const gmxsweep::Cell& cell, std::array<int, 2> materials, double share, int above = 0) {
		int walls = 0;
		for (const auto& vertex : cell.vertices)
		{
			float x, y, z;
			gmxmap::UnpackNormal(vertex.normal, x, y, z);
			const auto glow = gmx::world::ReadFarGlow(vertex.uv, vertex.colour);
			if (z > 0.1f)
			{
				EXPECT_EQ(glow.materials[0], -1);
				continue;
			}
			++walls;
			EXPECT_EQ(glow.materials, materials);
			EXPECT_NEAR(glow.shares[0] + glow.shares[1], share, share * 0.01);
			EXPECT_EQ(glow.above, above);
			if (materials[1] >= 0)
				EXPECT_NEAR(glow.shares[1], share / 2, share * 0.01);
		}
		EXPECT_GT(walls, 0);
	};
	// 320 high, a quarter of it under its floor
	check(CellOf(OneStyle(), RowsOf(Box, Flat, 80.0), recipe::Detail::Far), {0, -1}, 0.75);
	check(CellOf(OneStyle(), RowsOf(Box, Hipped), recipe::Detail::Far), {0, -1}, 1.0);
	// 3200 around, its box 2771
	check(CellOf(OneStyle(), RowsOf(Ell, Flat), recipe::Detail::Far), {0, -1}, 1.0, 2);
	auto shop = BuildingRecipe();
	shop.sharedRows[BuildingStyles].Add({0, 2, 1, 2, 3, 160, 200, 0, 10, 0, 0.5, 260, 0.5, 256, 256, 256, 256, 4, 4, 1, 1, 0xFF808080, 0xFF404040, 0xFF604040});
	shop.sharedRows[BuildingTints].Add({0xFFFFFFFF});
	shop.sharedRows[BuildingTints].Add({0xFFFF8040});
	// two storeys, the lower one the ground floor's
	check(CellOf(shop, RowsOf(Box, Flat), recipe::Detail::Far), {0, 2}, 1.0);

	// those a pixel or two big are found by their colour, and from above glow for those left out beside them: 8 of them for one
	std::vector<gmxlists::Rows> rows(3);
	rows[2].Add({100, 200, -10, 320, 400, 200, 32, 0, 0xFF804020, 0xFF404040});
	check(CellOf(shop, rows, recipe::Detail::Far, 472.0), {0, 2}, 1.0, 24);
	rows[2] = {};
	rows[2].Add({100, 200, -10, 320, 400, 200, 32, 0, 0xFF123456, 0xFF404040});
	for (const auto& vertex : CellOf(shop, rows, recipe::Detail::Far, 472.0).vertices)
		EXPECT_EQ(gmx::world::ReadFarGlow(vertex.uv, vertex.colour).materials[0], -1);
}

TEST(Building, FarBoxesAreClosed)
{
	const auto recipe = OneStyle();
	std::vector<gmxlists::Rows> rows(3);
	rows[2].Add({100, 200, -10, 300, 400, 200, 32, 0, 0xFF808080, 0xFF404040});
	rows[2].Add({5000, 200, 20, 300, 400, 200, 200, 80, 0xFF808080, 0xFF404040});
	const auto made = MakeOne(recipe, rows, recipe::Detail::Far);
	EXPECT_NEAR(made.open[0], 0.0, 1.0);
	EXPECT_NEAR(made.open[1], 0.0, 1.0);
	EXPECT_NEAR(made.above[3], 2.0 * 800.0 * 400.0, 10.0);
	EXPECT_EQ(made.low, -10.0);
	EXPECT_EQ(made.high, 360.0);
	// a square over half a map
	rows[2] = {};
	rows[2].Add({130000000, 200, -10, 300, 400, 200, 32, 0, 0xFF808080, 0xFF404040});
	EXPECT_EQ(MakeOne(recipe, rows, recipe::Detail::Far).high, 290.0);
}

TEST(Building, NothingCarriesOverFromOneSquareToTheNext)
{
	auto recipe = OneStyle();
	recipe.text = R"lua(
local count = 0
local kept = List "a"
function Build(given, shared, detail)
	count = count + 1
	kept:add(1)
	if count ~= 1 or kept:count() ~= 1 or before then error("not the first") end
	before = true
	if pcall or getfenv or ffi or string or io or os or debug or require then error("OPEN") end
end)lua";
	recipe::Builder builder(recipe, 4);
	const auto block = gmxlists::Pack(recipe.lists, std::vector<gmxlists::Rows>(3));
	for (int i = 0; i < 5; ++i)
	{
		gmxsweep::Cell cell;
		std::string error;
		EXPECT_TRUE(builder.Build(block, 0, recipe::Detail::Near, cell, error)) << error;
	}
}

TEST(Building, WhatAMapHasCantBeWritten)
{
	auto recipe = OneStyle();
	std::vector<gmxlists::Rows> rows(3);
	rows[0].Add({1, 2});
	const auto block = gmxlists::Pack(recipe.lists, rows);
	for (const char* text : {"given.corners:get(1).x = 5", "given.corners:add(1, 2)", "given.corners:clear()", "shared.styles:get(1).wall = 2", "shared.styles = 1", "shared.more = 1",
			 "given.corners:sort('x')", "math.floor = nil", "steps.offset(List 'group x y', List 'by', given.corners)", "local x = given.corners:get(1)[3]", "steps.faces(given.corners, given.corners)",
			 "local f, c = List 'material solid nx ny nz count', List 'x y z u v colour' f:add(9, 0, 0, 0, 1, 3) for i = 1, 3 do c:add(i, i * i, 0, 0, 0, 0) end steps.faces(f, c)",
			 "local f, c = List 'material solid nx ny nz count', List 'x y z u v colour' f:add(1, 0, 0, 0, 1, 3) c:add(1, 1, 1, 0, 0, 0) steps.faces(f, c)",
			 "local f, c = List 'material solid nx ny nz count', List 'x y z u v colour' f:add(1, 0, 0, 0, 1, 3) for i = 1, 3 do c:add(0 / 0, i, 0, 0, 0, 0) end steps.faces(f, c)",
			 "local v, t = List 'x y z nx ny nz u v colour', List 'a b c material solid' v:add(0, 0, 0, 0, 0, 1, 0, 0, 0) t:add(1, 1, 2, 1, 0) steps.mesh(v, t)"})
	{
		recipe.text = std::string("function Build(given, shared) ") + text + " error('OPEN') end";
		recipe::Builder builder(recipe, 4);
		gmxsweep::Cell cell;
		cell.vertices.resize(3);
		std::string error;
		EXPECT_FALSE(builder.Build(block, 0, recipe::Detail::Near, cell, error)) << text;
		EXPECT_EQ(error.find("OPEN"), std::string::npos) << text;
		EXPECT_EQ(cell.vertices.size(), 3u) << text;
	}
}

TEST(Building, ABrokenOneStopsAndIsLeftOut)
{
	auto recipe = OneStyle();
	recipe.text = "function Build() while true do end end";
	recipe::Builder builder(recipe, 4);
	builder.limits.seconds = 0.2;
	const auto block = gmxlists::Pack(recipe.lists, std::vector<gmxlists::Rows>(3));
	gmxsweep::Cell cell;
	std::string error;
	EXPECT_FALSE(builder.Build(block, 0, recipe::Detail::Near, cell, error));
	EXPECT_NE(error.find("too long"), std::string::npos) << error;
	EXPECT_FALSE(builder.Build(std::vector<std::uint8_t>{255, 255, 255, 255, 255, 1}, 0, recipe::Detail::Near, cell, error));
	recipe.steps = 99;
	recipe::Builder newer(recipe, 4);
	EXPECT_FALSE(newer.Build(block, 0, recipe::Detail::Near, cell, error));
	EXPECT_NE(error.find("newer"), std::string::npos) << error;
}
