#include "gmx/level/level.h"

#include "gmxmap.h"
#include "hammer/hammermesh.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace gmx;

TEST(Foliage, MeshFileKeepsItsPoints)
{
	hammermesh::Mesh mesh;
	mesh.id = 7;
	mesh.hasFoliage = true;
	mesh.foliage.origin[0] = -131072.0;
	mesh.foliage.origin[1] = 65536.0;
	mesh.foliage.origin[2] = 12.0;
	mesh.foliage.kinds = {"oak", "fan palm"};
	for (int i = 0; i < 300; ++i)
		mesh.foliage.points.push_back({{i * 3.0f, i * 5.0f, static_cast<float>(i)}, 400.0f + static_cast<float>(i), static_cast<std::uint16_t>(i % 2), static_cast<std::uint16_t>(i * 77)});
	auto bytes = hammermesh::Write({mesh}, {});
	std::vector<hammermesh::Mesh> meshes;
	std::vector<hammermesh::Curve> curves;
	std::string error;
	ASSERT_TRUE(hammermesh::Read(bytes.data(), bytes.size(), meshes, curves, &error)) << error;
	ASSERT_EQ(meshes.size(), 1u);
	ASSERT_TRUE(meshes[0].hasFoliage);
	EXPECT_EQ(meshes[0].foliage.kinds, mesh.foliage.kinds);
	EXPECT_EQ(meshes[0].foliage.origin[1], 65536.0);
	ASSERT_EQ(meshes[0].foliage.points.size(), 300u);
	EXPECT_EQ(meshes[0].foliage.points[299].turn, mesh.foliage.points[299].turn);
	EXPECT_EQ(meshes[0].foliage.points[299].position[1], 299 * 5.0f);
}

TEST(Foliage, StandsWhereItsRecordSays)
{
	gmxmap::FoliageCell cell{{-3, 5}, 0, 1, -100.0f, 0.5f};
	gmxmap::Foliage plant{};
	plant.x = 8192, plant.z = 300, plant.turn = 32, plant.size = 48, plant.model = 255;
	double origin[3];
	gmxmap::FoliageOrigin(cell, plant, origin);
	EXPECT_NEAR(origin[0], -2.5 * gmxmap::FoliageCellSize, 1.0);
	EXPECT_NEAR(origin[1], 5.0 * gmxmap::FoliageCellSize, 1.0);
	EXPECT_NEAR(origin[2], 50.0, 1e-3);
	EXPECT_EQ(gmxmap::FoliageScale(plant), 1.0f);
	EXPECT_EQ(gmxmap::FoliageYaw(plant), 90.0f);
	EXPECT_EQ(plant.model, 255u);
}

TEST(Foliage, CellsUnderABox)
{
	level::Level level;
	for (int y : {-2, 0, 4})
		for (int x : {-5, -1, 0, 1, 7})
			level.foliageCells.push_back({{x, y}, 0, 0, 0.0f, 1.0f});
	auto count = [&](double x0, double y0, double x1, double y1) {
		int found = 0;
		constexpr double S = gmxmap::FoliageCellSize;
		level.ForEachFoliageCell({{x0 * S, y0 * S, -1.0}, {x1 * S, y1 * S, 1.0}}, [&](const gmxmap::FoliageCell& cell) {
			++found;
			EXPECT_TRUE(cell.index[0] + 1 >= x0 && cell.index[0] <= x1 && cell.index[1] + 1 >= y0 && cell.index[1] <= y1);
		});
		return found;
	};
	EXPECT_EQ(count(-100, -100, 100, 100), 15);
	EXPECT_EQ(count(-0.5, 0.1, 1.5, 0.2), 3);
	EXPECT_EQ(count(2.1, -100, 6.5, 100), 0);
	EXPECT_EQ(count(0.5, 1.5, 0.6, 3.5), 0);
	EXPECT_EQ(count(6.5, 3.5, 7.5, 4.5), 1);
}
