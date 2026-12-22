#include "gmxsweep.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace
{
	struct Made
	{
		/// By material: the faces' area, and that seen from above
		double area[4] = {}, above[4] = {};
		/// The faces' areas times their normals added up: 0 for a shape without holes
		double open[3] = {};
		float low = 1e30f, high = -1e30f;
		int wrong = 0;
	};

	gmxmap::BuildingStyle Style()
	{
		gmxmap::BuildingStyle style{};
		style.wall = 0, style.ground = gmxmap::NoIndex, style.roofFlat = 1, style.roofPitched = 2, style.flat = 3;
		style.storeyHeight = 160.0f, style.bayWidth = 200.0f, style.pitch = 0.5f, style.roofScale = 0.5f;
		style.wallTexels[0] = style.wallTexels[1] = 256.0f;
		style.wallTiles = style.groundTiles = 4;
		return style;
	}

	Made MakeOne(const std::vector<gmxmap::BuildingPoint>& points, std::uint8_t roof, bool full, const gmxmap::BuildingStyle& style)
	{
		gmxmap::Building building{0.0f, 0.0f, 320.0f, 0, roof, static_cast<std::uint8_t>(points.size()), 0, 1234u};
		Made made;
		gmxbuilding::Make(building, points.data(), style, full, [&](std::uint32_t material, const gmxbuilding::Vertex* v, int count, bool) {
			for (int k = 2; k < count; ++k)
			{
				const float *a = v[0].position, *b = v[k - 1].position, *c = v[k].position;
				const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
				// clockwise from the front
				const double n[3] = {-(u[1] * w[2] - u[2] * w[1]) * 0.5, -(u[2] * w[0] - u[0] * w[2]) * 0.5, -(u[0] * w[1] - u[1] * w[0]) * 0.5};
				made.area[material] += std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
				made.above[material] += n[2];
				for (int axis = 0; axis < 3; ++axis)
					made.open[axis] += n[axis];
				made.wrong += n[0] * v[0].normal[0] + n[1] * v[0].normal[1] + n[2] * v[0].normal[2] < -1e-3;
			}
			for (int k = 0; k < count; ++k)
			{
				made.low = std::min(made.low, v[k].position[2]);
				made.high = std::max(made.high, v[k].position[2]);
			}
		});
		return made;
	}

	const std::vector<gmxmap::BuildingPoint> Box{{0, 0}, {800, 0}, {800, 400}, {0, 400}};
	/// An L, 800 by 800 less a 400 by 400 corner
	const std::vector<gmxmap::BuildingPoint> Ell{{0, 0}, {800, 0}, {800, 400}, {400, 400}, {400, 800}, {0, 800}};
}

TEST(GmxBuilding, FlatRoofCoversTheOutline)
{
	auto box = MakeOne(Box, gmxmap::RoofFlat, false, Style());
	EXPECT_NEAR(box.above[1], 800.0 * 400.0, 1.0);
	EXPECT_NEAR(box.area[0], 2400.0 * 320.0, 1.0);
	EXPECT_EQ(box.wrong, 0);
	auto ell = MakeOne(Ell, gmxmap::RoofFlat, false, Style());
	EXPECT_NEAR(ell.above[1], 800.0 * 800.0 - 400.0 * 400.0, 1.0);
	EXPECT_NEAR(ell.area[0], 3200.0 * 320.0, 1.0);
	EXPECT_EQ(ell.wrong, 0);
}

TEST(GmxBuilding, PitchedRoofMeetsItsWalls)
{
	for (auto roof : {gmxmap::RoofGabled, gmxmap::RoofHipped})
	{
		for (const auto& outline : {Box, Ell})
		{
			auto made = MakeOne(outline, roof, false, Style());
			EXPECT_NEAR(made.above[2], outline.size() == 4 ? 320000.0 : 480000.0, 2.0);
			// closed but for the ground
			EXPECT_NEAR(made.open[0], 0.0, 2.0);
			EXPECT_NEAR(made.open[1], 0.0, 2.0);
			EXPECT_EQ(made.wrong, 0);
			EXPECT_NEAR(made.low, 0.0, 1e-3);
		}
		// half the short side in, at a rise of a half
		EXPECT_NEAR(MakeOne(Box, roof, false, Style()).high, 320.0 + 200.0 * 0.5, 0.5);
	}
}

TEST(GmxBuilding, ParapetAndEavesOnlyNear)
{
	auto style = Style();
	style.parapet = 40.0f, style.overhang = 24.0f;
	auto near = MakeOne(Box, gmxmap::RoofFlat, true, style);
	EXPECT_NEAR(near.high, 360.0, 1e-3);
	EXPECT_NEAR(near.above[1], 320000.0, 1.0);
	EXPECT_EQ(near.wrong, 0);
	auto eaves = MakeOne(Box, gmxmap::RoofHipped, true, style);
	EXPECT_NEAR(eaves.above[2], 848.0 * 448.0, 2.0);
	EXPECT_EQ(eaves.wrong, 0);
}

TEST(GmxBuilding, FarBoxesAreClosed)
{
	gmxsweep::Data data;
	std::vector<gmxmap::BuildingBox> boxes(2);
	boxes[0] = {100, 200, -10, 300, 400, 200, 32, 0, 0, 0xFF808080u, 0xFF404040u};
	boxes[1] = {5000, 200, 20, 300, 400, 200, 200, 20, 0, 0xFF808080u, 0xFF404040u};
	data.shapeData.resize(ZSTD_compressBound(sizeof(boxes[0]) * 2));
	data.shapeData.resize(ZSTD_compress(data.shapeData.data(), data.shapeData.size(), boxes.data(), sizeof(boxes[0]) * 2, 1));
	gmxmap::BuildingFar square{};
	square.level = 1, square.count = 2, square.dataLength = static_cast<std::uint32_t>(data.shapeData.size());
	gmxsweep::Cell cell;
	ASSERT_TRUE(gmxsweep::BuildFarBuildings(data, square, 3, cell));
	ASSERT_EQ(cell.parts.size(), 1u);
	double open[3] = {}, above = 0.0;
	const auto& indices = cell.parts[0].indices;
	for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
	{
		const float *a = cell.vertices[indices[t]].position, *b = cell.vertices[indices[t + 1]].position, *c = cell.vertices[indices[t + 2]].position;
		const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
		const double n[3] = {-(u[1] * w[2] - u[2] * w[1]) * 0.5, -(u[2] * w[0] - u[0] * w[2]) * 0.5, -(u[0] * w[1] - u[1] * w[0]) * 0.5};
		float nx, ny, nz;
		gmxmap::UnpackNormal(cell.vertices[indices[t]].normal, nx, ny, nz);
		EXPECT_GE(n[0] * nx + n[1] * ny + n[2] * nz, -1.0);
		for (int axis = 0; axis < 3; ++axis)
			open[axis] += n[axis];
		above += n[2];
	}
	EXPECT_NEAR(open[0], 0.0, 200.0);
	EXPECT_NEAR(open[1], 0.0, 200.0);
	EXPECT_NEAR(above, 2.0 * 800.0 * 400.0, 200.0);
	// what isn't there isn't made
	square.dataLength += 1;
	EXPECT_FALSE(gmxsweep::BuildFarBuildings(data, square, 3, cell));
}

TEST(GmxBuilding, ALittleWayOffSmallOnesAreBoxesAndBigOnesKeepTheirOutline)
{
	gmxsweep::Data data;
	gmxmap::BuildingStyle style{};
	style.wall = style.roofFlat = style.roofPitched = 1, style.ground = gmxmap::NoIndex, style.flat = 9;
	style.wallTiles = style.groundTiles = 1, style.storeyHeight = 160.0f, style.bayWidth = 200.0f, style.roofScale = 1.0f;
	style.wallColour = 0xFF808080u, style.flatColour = 0xFF404040u;
	data.buildingStyles.push_back(style);
	auto materialsOf = [&](std::int16_t side) {
		gmxsweep::CellShapes shapes;
		shapes.buildingPoints = {{0, 0}, {side, 0}, {side, 400}, {0, 400}};
		gmxmap::Building building{};
		building.eave = 300.0f, building.pointCount = 4;
		shapes.buildings.push_back(building);
		gmxsweep::Cell cell;
		gmxsweep::AddPlainBuildings(data, shapes, cell);
		float high = 0.0f, wide = 0.0f;
		for (const auto& vertex : cell.vertices)
			high = std::max(high, vertex.position[2]), wide = std::max(wide, vertex.position[0]);
		EXPECT_NEAR(high, 300.0f, 0.1f);
		EXPECT_NEAR(wide, static_cast<float>(side), 0.5f);
		return cell.parts.empty() ? 0u : cell.parts[0].material;
	};
	EXPECT_EQ(materialsOf(600), 9u);
	EXPECT_EQ(materialsOf(2000), 1u);
}
