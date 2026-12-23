#include "recipe/build.h"
#include "recipe/builtin.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace recipe = gmx::recipe;

namespace
{
	gmxsweep::Cell Make(gmxrecipes::Recipe recipe, const std::vector<gmxlists::Rows>& rows, recipe::Detail detail)
	{
		recipe.sharedRows[0].Add({5});
		recipe.sharedRows[0].Add({7});
		recipe::Builder builder(recipe, 8);
		EXPECT_EQ(builder.Materials(), (std::vector<std::uint32_t>{5, 7}));
		gmxsweep::Cell cell;
		std::string error;
		EXPECT_TRUE(builder.Build(gmxlists::Pack(recipe.lists, rows), 0, detail, cell, error)) << error;
		return cell;
	}

	/// A slab 100 by 100 and 16 high: its top, walls down from its sides and a sloped triangle beside it
	std::vector<gmxlists::Rows> Slab()
	{
		std::vector<gmxlists::Rows> rows(recipe::SurfaceListCount);
		for (const auto& [x, y] : {std::pair{0, 0}, {0, 100}, {100, 100}, {100, 0}})
			rows[recipe::SurfacePoints].Add({static_cast<double>(x), static_cast<double>(y), 16});
		rows[recipe::SurfacePoints].Add({200, 50, 0});
		rows[recipe::SurfaceMappings].Add({2, 0, 0, 2});
		rows[recipe::SurfaceMappings].Add({4, 0, 4, 0});
		rows[recipe::SurfacePieces].Add({recipe::SurfaceFlat, 1, 1, 0, 0, 10, 20, 1});
		rows[recipe::SurfaceFans].Add({4});
		// clockwise from above
		for (const int point : {0, 1, 2, 3})
			rows[recipe::SurfaceCorners].Add({static_cast<double>(point)});
		rows[recipe::SurfacePieces].Add({recipe::SurfaceWall, 1, 1, 1, 1, 0, 0, 4});
		for (int k = 0; k < 4; ++k)
			rows[recipe::SurfaceWalls].Add({static_cast<double>((k + 1) % 4), static_cast<double>(k), 16, 0, static_cast<double>(k % 2)});
		rows[recipe::SurfacePieces].Add({recipe::SurfaceOther, 0, 1, 0, 0, 0, 0, 3});
		for (const int point : {3, 2, 4})
			rows[recipe::SurfaceLoose].Add({static_cast<double>(point), 1, 2});
		return rows;
	}
}

TEST(Surface, PiecesFaceOutAndKeepTheirTexels)
{
	const auto cell = Make(recipe::SurfaceRecipe(), Slab(), recipe::Detail::Near);
	ASSERT_EQ(cell.parts.size(), 3u);
	double open[3] = {};
	for (const auto& part : cell.parts)
	{
		for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const auto *a = cell.vertices[part.indices[t]].position, *b = cell.vertices[part.indices[t + 1]].position, *c = cell.vertices[part.indices[t + 2]].position;
			const double u[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, v[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const double n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
			for (const auto i : {part.indices[t], part.indices[t + 1], part.indices[t + 2]})
			{
				float x, y, z;
				gmxmap::UnpackNormal(cell.vertices[i].normal, x, y, z);
				EXPECT_GT(n[0] * x + n[1] * y + n[2] * z, 0.0);
			}
			if (part.collides)
			{
				for (int k = 0; k < 3; ++k)
					open[k] += n[k] * 0.5;
			}
		}
	}
	// the slab has all but its underside
	EXPECT_NEAR(open[0], 0.0, 1e-3);
	EXPECT_NEAR(open[1], 0.0, 1e-3);
	EXPECT_NEAR(open[2], 100.0 * 100.0, 1e-3);
	EXPECT_FLOAT_EQ(cell.vertices[2].uv[0], 210.0f);
	EXPECT_FLOAT_EQ(cell.vertices[2].uv[1], 220.0f);
}

TEST(Surface, WallsAroundACornerAreShadedAsOneWhenItsWide)
{
	for (const auto& [turn, same] : {std::pair{10.0, true}, {80.0, false}})
	{
		std::vector<gmxlists::Rows> rows(recipe::SurfaceListCount);
		const double way = turn * 3.14159265 / 180.0;
		rows[recipe::SurfacePoints].Add({0, 0, 50});
		rows[recipe::SurfacePoints].Add({100, 0, 50});
		rows[recipe::SurfacePoints].Add({100 + std::round(1600 * std::cos(way)) / 16.0, std::round(1600 * std::sin(way)) / 16.0, 50});
		rows[recipe::SurfaceMappings].Add({1, 0, 1, 0});
		rows[recipe::SurfacePieces].Add({recipe::SurfaceWall, 1, 1, 0, 0, 0, 0, 2});
		rows[recipe::SurfaceWalls].Add({0, 1, 50, 0, 0});
		rows[recipe::SurfaceWalls].Add({1, 2, 50, 0, 0});
		const auto cell = Make(recipe::SurfaceRecipe(), rows, recipe::Detail::Near);
		ASSERT_EQ(cell.vertices.size(), 8u);
		// the first's right top and the second's left top
		EXPECT_EQ(cell.vertices[1].normal == cell.vertices[4].normal, same) << turn;
	}
}

TEST(Surface, OnlyWhatFacesUpFarOff)
{
	const auto cell = Make(recipe::SurfaceRecipe(), Slab(), recipe::Detail::Far);
	ASSERT_EQ(cell.parts.size(), 1u);
	EXPECT_EQ(cell.parts[0].material, 5u);
	EXPECT_FALSE(cell.parts[0].collides);
	EXPECT_EQ(cell.parts[0].indices.size(), 9u);
}

TEST(Panel, QuadsLieOnTheirPlane)
{
	std::vector<gmxlists::Rows> rows(2);
	rows[recipe::PanelPlanes].Add({10, 20, 30, 0, 1, 0, 0, 0, 1, 1, 2});
	rows[recipe::PanelQuads].Add({0, 64, 32, 0, 0, 0, 128, 64});
	rows[recipe::PanelQuads].Add({64, 96, 32, 0, 1, 2, 3, 4});
	const auto cell = Make(recipe::PanelRecipe(), rows, recipe::Detail::Near);
	ASSERT_EQ(cell.vertices.size(), 8u);
	ASSERT_EQ(cell.parts.size(), 1u);
	EXPECT_EQ(cell.parts[0].material, 7u);
	EXPECT_FALSE(cell.parts[0].collides);
	float x, y, z;
	gmxmap::UnpackNormal(cell.vertices[0].normal, x, y, z);
	EXPECT_NEAR(x, 1.0f, 0.01f);
	for (const auto& vertex : cell.vertices)
		EXPECT_FLOAT_EQ(vertex.position[0], 10.0f);
	EXPECT_FLOAT_EQ(cell.vertices[0].position[2], 62.0f);
	EXPECT_FLOAT_EQ(cell.vertices[2].position[1], 84.0f);
	EXPECT_FLOAT_EQ(cell.vertices[2].uv[0], 128.0f);
}
