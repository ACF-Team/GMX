#include "recipe/build.h"
#include "recipe/building_lists.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace recipe = gmx::recipe;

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

	Made MakeOne(const gmxrecipes::Recipe& recipe, const std::vector<gmxlists::Rows>& rows, recipe::Detail detail)
	{
		recipe::Builder builder(recipe, 4);
		gmxsweep::Cell cell;
		std::string error;
		EXPECT_TRUE(builder.Build(gmxlists::Pack(recipe.lists, rows), 0, detail, cell, error)) << error;
		return Measure(cell);
	}

	Made MakeOne(const Outline& outline, Roof roof, recipe::Detail detail, const gmxrecipes::Recipe& recipe = BuildingRecipe())
	{
		std::vector<gmxlists::Rows> rows(3);
		for (const auto& [x, y] : outline)
			rows[0].Add({x, y});
		rows[1].Add({static_cast<double>(outline.size()), 0, 0, 0, 320, static_cast<double>(roof), 1234});
		return MakeOne(recipe, rows, detail);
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
	const auto recipe = BuildingRecipe(40.0, 24.0);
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

TEST(Building, FarBoxesAreClosed)
{
	const auto recipe = BuildingRecipe();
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
	auto recipe = BuildingRecipe();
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
	auto recipe = BuildingRecipe();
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
	auto recipe = BuildingRecipe();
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
