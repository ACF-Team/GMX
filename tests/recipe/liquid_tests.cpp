#include "recipe/build.h"
#include "recipe/builtin.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace recipe = gmx::recipe;

namespace
{
	gmxrecipes::Recipe TwoLakes()
	{
		auto recipe = recipe::LiquidRecipe();
		auto& rows = recipe.sharedRows;
		rows[recipe::LiquidBodies].Add({3, 4, 32, 0, 1024.25, 600, 300, 0, 0, 512, 12});
		rows[recipe::LiquidBodies].Add({3, -1, 16, 0, -72, 96, 0, 0, 0, 512, 0});
		rows[recipe::LiquidRings].Add({0, 4});
		rows[recipe::LiquidRings].Add({0, 3});
		rows[recipe::LiquidRings].Add({1, 3});
		for (double n = 0; n < 10; ++n)
			rows[recipe::LiquidCorners].Add({n * 100.0625, 5e6 - n});
		return recipe;
	}
}

TEST(LiquidRecipe, BodiesComeWithTheirRings)
{
	recipe::Builder builder(TwoLakes(), 5);
	recipe::Liquids liquids;
	std::string error;
	// what's there already stays
	ASSERT_TRUE(builder.Whole(liquids, error)) << error;
	ASSERT_TRUE(builder.Whole(liquids, error)) << error;
	ASSERT_EQ(liquids.bodies.size(), 4u);
	ASSERT_EQ(liquids.rings.size(), 6u);
	ASSERT_EQ(liquids.corners.size(), 20u);
	const auto& lake = liquids.bodies[2];
	EXPECT_EQ(lake.material, 3);
	EXPECT_EQ(lake.under, 4);
	EXPECT_EQ(lake.contents, 32u);
	EXPECT_EQ(lake.height, 1024.25);
	EXPECT_EQ(lake.low, 300.0);
	EXPECT_EQ(lake.model, 12u);
	EXPECT_EQ(liquids.bodies[1].under, -1);
	EXPECT_EQ(liquids.rings[4].body, 2u);
	EXPECT_EQ(liquids.rings[4].cornerFirst, 14u);
	EXPECT_EQ(liquids.rings[4].cornerCount, 3u);
	EXPECT_EQ(liquids.corners[9][0], 900.5625);
}

TEST(LiquidRecipe, WhatCantBeIsLeftOut)
{
	const auto fails = [](auto&& change) {
		auto recipe = TwoLakes();
		change(recipe);
		recipe::Builder builder(std::move(recipe), 5);
		builder.limits.seconds = 0.2;
		recipe::Liquids liquids;
		std::string error;
		EXPECT_FALSE(builder.Whole(liquids, error));
		EXPECT_TRUE(liquids.bodies.empty() && liquids.rings.empty() && liquids.corners.empty());
		return error;
	};
	EXPECT_NE(fails([](auto& r) { r.sharedRows[recipe::LiquidBodies].values[0] = 5; }).find("material"), std::string::npos);
	EXPECT_NE(fails([](auto& r) { r.sharedRows[recipe::LiquidRings].values[5] = 4; }).find("corners"), std::string::npos);
	EXPECT_NE(fails([](auto& r) { r.sharedRows[recipe::LiquidRings].values[0] = 7; }).find("ring"), std::string::npos);
	EXPECT_NE(fails([](auto& r) { r.sharedRows[recipe::LiquidCorners].values[3] = 1e300; }).find("far"), std::string::npos);
	EXPECT_NE(fails([](auto& r) { r.steps = 99; }).find("newer GMX"), std::string::npos);
	for (const char* step : {"steps.mesh(List \"x y z nx ny nz u v colour\", List \"a b c material solid\")", "steps.faces(List \"material solid nx ny nz count\", List \"x y z u v colour\")"})
		EXPECT_NE(fails([&](auto& r) { r.text = std::string("function Build() end function Whole() ") + step + " end"; }).find("in Build"), std::string::npos) << step;
	EXPECT_NE(fails([](auto& r) { r.text = "function Whole(shared) while true do end end function Build() end"; }).find("too long"), std::string::npos);
}

TEST(LiquidRecipe, RiversHaveASurface)
{
	auto recipe = TwoLakes();
	recipe.sharedRows[recipe::LiquidBodies].Add({1, -1, 32, 0, 0, 0, 0, 0, 200, 512, 0});
	recipe.sharedRows[recipe::LiquidRivers].Add({2, 5000, 0, 0, 0, 0});
	std::vector<gmxlists::Rows> rows(recipe.lists.size());
	rows[recipe::LiquidStretches].Add({0, 256, 5});
	// to the north, and over an edge
	rows[recipe::LiquidRows].Add({1000, 100, 900, 16384, 200, 60, 1});
	rows[recipe::LiquidRows].Add({1000, 300, 880, 16384, 200, 60, 1.5});
	rows[recipe::LiquidRows].Add({1000, 500, 870, 16384, 200, 60, 2});
	rows[recipe::LiquidRows].Add({1000, 540, 300, 16384, 240, 80, 1});
	rows[recipe::LiquidRows].Add({1000, 900, 290, 16384, 240, 80, 1});
	const auto block = gmxlists::Pack(recipe.lists, rows);
	recipe::Builder builder(recipe, 5);
	recipe::LiquidSurface near_, far;
	std::string error;
	ASSERT_TRUE(builder.Surface(block, recipe::Detail::Near, near_, error)) << error;
	ASSERT_TRUE(builder.Surface(block, recipe::Detail::Far, far, error)) << error;
	ASSERT_EQ(near_.corners.size(), 25u);
	EXPECT_EQ(far.corners.size(), 15u);
	// none over the edge
	EXPECT_EQ(near_.triangles.size(), 3u * 8u);
	EXPECT_EQ(far.triangles.size(), 3u * 4u);
	const auto& middle = near_.corners[7];
	EXPECT_NEAR(middle.x, 1000.0, 1e-3);
	EXPECT_NEAR(middle.flow[0], 0.0, 1e-3);
	EXPECT_NEAR(middle.flow[1], 300.0, 1e-3);
	EXPECT_EQ(middle.depth, 60.0f);
	EXPECT_NEAR(std::abs(near_.corners[5].x - 1000.0f), 100.0, 1e-3);
	EXPECT_LT(near_.corners[5].flow[1], 150.0f);
	for (const auto& t : near_.triangles)
	{
		const auto &a = near_.corners[t.corners[0]], &b = near_.corners[t.corners[1]], &c = near_.corners[t.corners[2]];
		EXPECT_GT((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x), 0.0f);
		EXPECT_EQ(t.body, 2u);
		EXPECT_EQ(t.other, recipe::NoLiquid);
	}
	ASSERT_EQ(near_.drops.size(), 1u);
	EXPECT_EQ(near_.drops[0].pointCount, 2u);
	EXPECT_EQ(near_.points[0].z, 870.0f);
	EXPECT_EQ(near_.points[1].z, 300.0f);
	EXPECT_EQ(near_.points[0].speed, 400.0f);
	// it has no triangles for what's solid
	gmxsweep::Cell cell;
	ASSERT_TRUE(builder.Build(block, 0, recipe::Detail::Near, cell, error)) << error;
	EXPECT_TRUE(cell.vertices.empty());

	const auto fails = [&](const char* text) {
		recipe.text = text;
		recipe::Builder broken(recipe, 5);
		EXPECT_FALSE(broken.Surface(block, recipe::Detail::Near, near_, error)) << text;
		EXPECT_EQ(near_.corners.size(), 25u);
	};
	fails("function Build() local c, t = List \"x y z depth flowx flowy share otherheight\", List \"a b c body other way\" c:add(0, 0, 0, 1, 0, 0, 0, 0) t:add(1, 1, 2, 1, 0, 0) steps.liquidsurface(c, t) end");
	fails("function Build() local c, t = List \"x y z depth flowx flowy share otherheight\", List \"a b c body other way\" c:add(0, 0, 0, -1, 0, 0, 0, 0) steps.liquidsurface(c, t) end");
	fails("function Build() local d, p = List \"body count\", List \"x y z wayx wayy width depth speed\" d:add(1, 3) p:add(0, 0, 0, 1, 0, 1, 1, 1) p:add(0, 0, 0, 1, 0, 1, 1, 1) steps.liquiddrops(d, p) end");
	fails("function Build(given, shared) steps.liquidareas(shared.bodies, shared.rings, shared.corners) end");
}

TEST(LiquidRecipe, OthersHaveNothingForTheWholeMap)
{
	recipe::Builder builder(recipe::SurfaceRecipe(), 5);
	recipe::Liquids liquids;
	std::string error;
	EXPECT_TRUE(builder.Whole(liquids, error)) << error;
	EXPECT_TRUE(liquids.bodies.empty());
}
