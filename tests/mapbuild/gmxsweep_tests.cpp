#include "../../tools/mapbuild/common/gmxsweep.h"

#include <gtest/gtest.h>

#include <cmath>

namespace
{
	/// A strip 100 wide going 200 along +y at height 10, its section drawn from +x to -x so it faces up
	gmxsweep::Data Strip()
	{
		gmxsweep::Data data;
		data.profiles.push_back({0, 1});
		data.sections.push_back({gmxmap::NoIndex, 0, 2, 0});
		data.points.push_back({50.0f, 0.0f});
		data.points.push_back({-50.0f, 0.0f});
		gmxmap::Sweep sweep{};
		sweep.profile = 0;
		sweep.material = 3;
		sweep.rowFirst = 0;
		sweep.rowCount = 2;
		sweep.flags = gmxmap::SweepCollides;
		sweep.scale[0] = sweep.scale[1] = 0.25f;
		data.sweeps.push_back(sweep);
		for (float y : {0.0f, 200.0f})
		{
			gmxmap::SweepRow row{};
			row.position[1] = y;
			row.position[2] = 10.0f;
			// going along +y with up +z, right is +x
			row.right[0] = 32767;
			row.up[2] = 32767;
			row.radius = 1.0f;
			row.along = y;
			data.rows.push_back(row);
		}
		gmxmap::SweepCell cell{};
		cell.sweepCount = 1;
		data.cells.push_back(cell);
		return data;
	}
}

TEST(GmxSweep, StripFacesUp)
{
	auto data = Strip();
	std::string error;
	ASSERT_TRUE(gmxsweep::Valid(data, 4, &error)) << error;
	gmxsweep::Cell cell;
	gmxsweep::Build(data, 0, cell);
	ASSERT_EQ(cell.vertices.size(), 4u);
	ASSERT_EQ(cell.parts.size(), 1u);
	EXPECT_EQ(cell.parts[0].material, 3u);
	EXPECT_TRUE(cell.parts[0].collides);
	ASSERT_EQ(cell.parts[0].indices.size(), 6u);
	for (const auto& vertex : cell.vertices)
	{
		float x, y, z;
		gmxmap::UnpackNormal(vertex.normal, x, y, z);
		EXPECT_NEAR(z, 1.0f, 0.01f);
		EXPECT_FLOAT_EQ(vertex.position[2], 10.0f);
	}
	// clockwise seen from above, as the map's triangles are
	const auto& indices = cell.parts[0].indices;
	for (std::size_t t = 0; t < indices.size(); t += 3)
	{
		const auto &a = cell.vertices[indices[t]], &b = cell.vertices[indices[t + 1]], &c = cell.vertices[indices[t + 2]];
		float cross = (c.position[0] - a.position[0]) * (b.position[1] - a.position[1]) - (c.position[1] - a.position[1]) * (b.position[0] - a.position[0]);
		EXPECT_GT(cross, 0.0f);
	}
	// texels: 100 units across and 200 along at a quarter unit a texel
	EXPECT_FLOAT_EQ(cell.vertices[1].uv[0], 400.0f);
	EXPECT_FLOAT_EQ(cell.vertices[2].uv[1], 800.0f);
}

TEST(GmxSweep, SharpCornerSplitsVertices)
{
	auto data = Strip();
	// a kerb: down a side past the strip's edge
	data.sections[0].pointCount = 3;
	data.points.push_back({-50.0f, -20.0f});
	gmxsweep::Cell cell;
	gmxsweep::Build(data, 0, cell);
	// the corner has a vertex for each face in each row
	EXPECT_EQ(cell.vertices.size(), 8u);
	EXPECT_EQ(cell.parts[0].indices.size(), 12u);
}

TEST(GmxSweep, RangesChecked)
{
	auto data = Strip();
	data.sweeps[0].rowCount = 3;
	EXPECT_FALSE(gmxsweep::Valid(data, 4));
	data = Strip();
	EXPECT_FALSE(gmxsweep::Valid(data, 3));
	data = Strip();
	data.sections[0].pointCount = 1;
	EXPECT_FALSE(gmxsweep::Valid(data, 4));
}

TEST(GmxSweep, FarKeepsBendsAndDropsNarrow)
{
	auto data = Strip();
	// a kerb beside the strip, and rows that only bend at the fourth of six
	data.profiles[0].sectionCount = 2;
	data.sections.push_back({gmxmap::NoIndex, 2, 2, 0});
	data.points.push_back({-50.0f, 4.0f});
	data.points.push_back({-58.0f, 4.0f});
	data.rows.clear();
	const float path[6][2] = {{0, 0}, {0, 100}, {0, 200}, {0, 300}, {100, 400}, {200, 500}};
	for (const auto& at : path)
	{
		gmxmap::SweepRow row{};
		row.position[0] = at[0];
		row.position[1] = at[1];
		row.right[0] = 32767;
		row.up[2] = 32767;
		row.radius = 1.0f;
		row.along = at[1];
		data.rows.push_back(row);
	}
	data.sweeps[0].rowCount = 6;
	data.sweeps[0].width = 108.0f;
	gmxsweep::Cell cell;
	gmxsweep::BuildFar(data, 0, {1.0f, 4096.0f, 20.0f, true}, cell);
	// the strip alone, with rows at its ends and its bend
	ASSERT_EQ(cell.parts.size(), 1u);
	EXPECT_FALSE(cell.parts[0].collides);
	EXPECT_EQ(cell.vertices.size(), 6u);
	EXPECT_EQ(cell.parts[0].indices.size(), 12u);
	EXPECT_FLOAT_EQ(cell.vertices[2].position[1], 300.0f);
	// wider by the tolerance each side
	EXPECT_FLOAT_EQ(cell.vertices[0].position[0], 51.0f);
	EXPECT_FLOAT_EQ(cell.vertices[1].position[0], -51.0f);

	// no further than 150 between rows, and nothing too narrow: every row of both
	cell = {};
	gmxsweep::BuildFar(data, 0, {1.0f, 150.0f, 0.0f, true}, cell);
	EXPECT_EQ(cell.vertices.size(), 24u);
}

TEST(GmxSweep, FarSkirts)
{
	auto data = Strip();
	gmxsweep::Cell cell;
	gmxsweep::BuildFar(data, 0, {1.0f, 4096.0f, 0.0f, true, true}, cell);
	// each row's two edges twice more, the second as the skirt, and walls down both sides and both ends
	EXPECT_EQ(cell.vertices.size(), 12u);
	EXPECT_EQ(cell.skirt.size(), 4u);
	ASSERT_EQ(cell.parts.size(), 1u);
	EXPECT_EQ(cell.parts[0].indices.size(), 6u + 2u * 6u + 2u * 12u);
	for (auto v : cell.skirt)
		EXPECT_FLOAT_EQ(cell.vertices[v].position[0], cell.vertices[v - 2].position[0]);
}
