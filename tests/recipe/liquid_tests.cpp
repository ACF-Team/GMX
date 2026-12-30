#include "recipe/build.h"
#include "recipe/builtin.h"

#include <gtest/gtest.h>

#include <string>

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

TEST(LiquidRecipe, OthersHaveNothingForTheWholeMap)
{
	recipe::Builder builder(recipe::SurfaceRecipe(), 5);
	recipe::Liquids liquids;
	std::string error;
	EXPECT_TRUE(builder.Whole(liquids, error)) << error;
	EXPECT_TRUE(liquids.bodies.empty());
}
