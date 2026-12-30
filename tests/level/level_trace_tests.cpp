#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "level/test_level.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace
{
	using gmx::level::test::MakeLevel;
	constexpr std::uint32_t MaskSolid = gmxmap::ContentsSolid;
}

TEST(LevelTrace, RayStopsOnTheCubesTop)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {32, 32, 200}, {0, 0, -200}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(200.0 - 200.0 * hit.fraction, 64.0, 0.1);
	EXPECT_EQ(hit.normal, (gmx::math::Vector3d{0, 0, 1}));
	EXPECT_DOUBLE_EQ(hit.distance, 64.0);
	EXPECT_EQ(hit.contents, gmxmap::ContentsSolid);
	EXPECT_EQ(hit.material, 0u);
	EXPECT_FALSE(hit.startSolid);
}

TEST(LevelTrace, HugeSweepsHitWhatShortOnesDo)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	// from far above and far out, ending far below: only the part over the level is walked
	auto hit = gmx::level::Trace(*level, {1000, -700, 1e12}, {0, 0, -2e12}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(1e12 - 2e12 * hit.fraction, -100.0, 1.0);
	auto across = gmx::level::Trace(*level, {-1e15, 32, 32}, {2e15, 0, 0}, {}, MaskSolid);
	ASSERT_LT(across.fraction, 1.0);
	EXPECT_EQ(across.normal, (gmx::math::Vector3d{-1, 0, 0}));
	auto box = gmx::level::Trace(*level, {1000, -700, 0}, {}, {1e12, 1e12, 1e12}, MaskSolid);
	EXPECT_TRUE(box.startSolid);
}

TEST(LevelTrace, BigBoxesAreWalkedInFewPieces)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	constexpr double most = 1.7976931348623157e308;
	gmx::math::Vector3d delta{0, 1e-207, most}, extents{1e-159, 1e9, 9e15};
	double enter = 0.0, leave = 0.0;
	ASSERT_TRUE(gmx::level::SweepWithin(*level, {}, delta, extents, enter, leave));
	EXPECT_EQ(gmx::level::PiecesOf(*level, delta, enter, leave, extents), 1);
	auto hit = gmx::level::Trace(*level, {}, delta, extents, MaskSolid);
	EXPECT_TRUE(hit.startSolid);

	// big enough that squaring overflows
	gmx::math::Vector3d huge{2e243, 2e243, 2e243};
	ASSERT_TRUE(gmx::level::SweepWithin(*level, {}, huge, huge, enter, leave));
	EXPECT_EQ(gmx::level::PiecesOf(*level, huge, enter, leave, huge), 1);
}

TEST(LevelTrace, NonFiniteSweepsHitNothing)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	double inf = INFINITY, nan = NAN;
	for (const auto& [start, delta, extents] : {std::tuple<gmx::math::Vector3d, gmx::math::Vector3d, gmx::math::Vector3d>{{inf, 0, 0}, {-inf, 0, 0}, {}},
			 {{0, 0, 1e300}, {0, 0, -inf}, {}}, {{nan, nan, nan}, {0, 0, -100}, {}}, {{32, 32, 200}, {0, 0, nan}, {}},
			 {{32, 32, 200}, {0, 0, -200}, {inf, inf, inf}}})
	{
		auto hit = gmx::level::Trace(*level, start, delta, extents, MaskSolid);
		EXPECT_EQ(hit.fraction, 1.0);
		EXPECT_FALSE(hit.startSolid);
	}
}

TEST(LevelTrace, BoxStopsItsExtentShortOfTheCube)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {-100, 32, 32}, {200, 0, 0}, {16, 16, 16}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(-100.0 + 200.0 * hit.fraction, -16.0, 0.1);
	EXPECT_EQ(hit.normal, (gmx::math::Vector3d{-1, 0, 0}));
}

TEST(LevelTrace, RayLandsOnTheGround)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {1000, -700, 0}, {0, 0, -1000}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(-1000.0 * hit.fraction, -100.0, 0.1);
	EXPECT_NEAR(hit.normal.z, 1.0, 1e-9);
	EXPECT_EQ(hit.material, 0u);
}

TEST(LevelTrace, BoxSlidesAlongTheGround)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	// a player's hull resting just above flat ground, moving across many cells
	auto hit = gmx::level::Trace(*level, {-3000, -3000, -100 + 36 + 0.1}, {2500, 1800, 0}, {16, 16, 36}, MaskSolid);
	EXPECT_EQ(hit.fraction, 1.0);
	EXPECT_FALSE(hit.startSolid);
}

TEST(LevelTrace, UnderTheGroundIsSolid)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {500, 500, -150}, {0, 0, 0}, {}, MaskSolid);
	EXPECT_TRUE(hit.startSolid);
	EXPECT_EQ(gmx::level::PointContents(*level, {500, 500, -150}), gmxmap::ContentsSolid);
	EXPECT_EQ(gmx::level::PointContents(*level, {500, 500, -40}), 0u);
}

TEST(LevelTrace, TheSeaIsWaterAboveTheGround)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	EXPECT_EQ(gmx::level::PointContents(*level, {500, 500, -60}), gmxmap::ContentsWater);
	EXPECT_EQ(gmx::level::PointContents(*level, {500, 500, -120}), gmxmap::ContentsSolid);
	EXPECT_EQ(gmx::level::PointContents(*level, {20000, 500, -60}), gmxmap::ContentsWater);
	auto hit = gmx::level::Trace(*level, {20000, 0, 0}, {0, 0, -100}, {}, gmxmap::ContentsWater);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(-100.0 * hit.fraction, -50.0, 0.1);
	EXPECT_EQ(hit.contents, gmxmap::ContentsWater);
}

namespace
{
	gmxmap::Sea Shallow()
	{
		gmxmap::Sea sea{};
		sea.surface = 500.0;
		sea.bottom = 300.0;
		sea.areaMin[0] = sea.areaMin[1] = -400.0;
		sea.areaMax[0] = sea.areaMax[1] = 400.0;
		sea.surfaceMaterial = 0;
		sea.undersideMaterial = gmxmap::NoIndex;
		sea.contents = gmxmap::ContentsWater;
		return sea;
	}
}

TEST(LevelTrace, OutlinedLiquidsAreOneBody)
{
	// the same square as a box, and from an outline that's cut into many pieces
	auto box = MakeLevel(), outlined = MakeLevel();
	ASSERT_TRUE(box && outlined);
	gmx::liquid::Area::Ring ring;
	for (int side = 0; side < 4; ++side)
	{
		for (double along : {-400.0, -270.0, -11.0, 3.5, 150.0, 262.0})
		{
			const double x = side % 2 ? 400.0 : along, y = side % 2 ? along : -400.0;
			ring.push_back(side < 2 ? std::array<double, 2>{x, y} : std::array<double, 2>{-x, -y});
		}
	}
	box->liquids = {gmx::liquid::Area(Shallow())};
	outlined->liquids = {gmx::liquid::Area(Shallow(), {ring})};
	box->liquidCells.Make(box->liquids);
	outlined->liquidCells.Make(outlined->liquids);
	ASSERT_FALSE(outlined->liquids[0].Whole());

	std::mt19937 random(7);
	std::uniform_real_distribution<double> across(-700.0, 700.0), up(200.0, 600.0), size(0.0, 40.0);
	int hits = 0, inside = 0, all = 0;
	for (int i = 0; i < 20000; ++i)
	{
		const gmx::math::Vector3d start{across(random), across(random), up(random)}, end{across(random), across(random), up(random)};
		const auto extents = i % 2 ? gmx::math::Vector3d{size(random), size(random), size(random)} : gmx::math::Vector3d{};
		const auto a = gmx::level::Trace(*box, start, end - start, extents, gmxmap::ContentsWater);
		const auto b = gmx::level::Trace(*outlined, start, end - start, extents, gmxmap::ContentsWater);
		ASSERT_NEAR(a.fraction, b.fraction, 1e-9) << i;
		ASSERT_NEAR(a.fractionLeftSolid, b.fractionLeftSolid, 1e-9) << i;
		ASSERT_EQ(a.startSolid, b.startSolid) << i;
		ASSERT_EQ(a.allSolid, b.allSolid) << i;
		ASSERT_EQ(a.contents, b.contents) << i;
		ASSERT_EQ(a.material, b.material) << i;
		ASSERT_NEAR(a.normal.x, b.normal.x, 1e-12) << i;
		ASSERT_NEAR(a.normal.y, b.normal.y, 1e-12) << i;
		ASSERT_NEAR(a.normal.z, b.normal.z, 1e-12) << i;
		ASSERT_EQ(gmx::level::PointContents(*box, start), gmx::level::PointContents(*outlined, start)) << i;
		hits += a.fraction < 1.0 && !a.startSolid;
		inside += a.startSolid;
		all += a.allSolid;
	}
	EXPECT_GT(hits, 1000);
	EXPECT_GT(inside, 1000);
	EXPECT_GT(all, 500);
}

TEST(LevelTrace, AnIslandIsntInTheLiquid)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	const gmx::liquid::Area::Ring shore{{-400, -400}, {400, -400}, {400, 400}, {-400, 400}}, island{{-100, -100}, {0, 120}, {100, -100}};
	level->liquids = {gmx::liquid::Area(Shallow(), {shore, island})};
	level->liquidCells.Make(level->liquids);
	EXPECT_EQ(gmx::level::PointContents(*level, {-300, 0, 400}), gmxmap::ContentsWater);
	EXPECT_EQ(gmx::level::PointContents(*level, {0, 0, 400}), 0u);
	EXPECT_EQ(gmx::level::PointContents(*level, {0, 0, 600}), 0u);
	// from over the island into the water beside it
	const auto out = gmx::level::Trace(*level, {0, -50, 400}, {-300, 0, 0}, {}, gmxmap::ContentsWater);
	EXPECT_FALSE(out.startSolid);
	EXPECT_NEAR(-300.0 * out.fraction, -100.0 + 50.0 * 100.0 / 220.0, 0.1);
	EXPECT_GT(out.normal.x, 0.9);
	// from the water over the island into the water again
	const auto over = gmx::level::Trace(*level, {-300, -50, 400}, {600, 0, 0}, {}, gmxmap::ContentsWater);
	EXPECT_TRUE(over.startSolid);
	EXPECT_FALSE(over.allSolid);
	EXPECT_NEAR(-300.0 + 600.0 * over.fractionLeftSolid, -100.0 + 50.0 * 100.0 / 220.0, 0.1);
	EXPECT_NEAR(-300.0 + 600.0 * over.fraction, 100.0 - 50.0 * 100.0 / 220.0, 0.1);
	EXPECT_FALSE(gmx::level::Trace(*level, {0, 0, 600}, {0, 0, -250}, {}, gmxmap::ContentsWater).fraction < 1.0);
}

TEST(LevelTrace, RiversAreOneBody)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	level->liquids.clear();
	level->liquidCells.Make({});
	// 300 wide from (-600, 0) to (600, 0), down from 520 to 400, 90 deep, in uneven parts
	gmx::recipe::LiquidSurface made;
	const auto height = [](double x) { return 460.0 - x * 0.1; };
	for (double x : {-600.0, -350.0, -330.0, 20.0, 190.0, 600.0})
	{
		for (double y : {-150.0, 40.0, 150.0})
			made.corners.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(height(x)), 90.0f, {50.0f, 0.0f}, 0.0f, 0.0});
		const auto at = static_cast<std::uint32_t>(made.corners.size()) - 3;
		for (std::uint32_t k = 0; at && k < 2; ++k)
		{
			made.triangles.push_back({{at - 3 + k, at + k, at + k + 1}, 0, gmx::recipe::NoLiquid, 0});
			made.triangles.push_back({{at - 3 + k, at + k + 1, at - 2 + k}, 0, gmx::recipe::NoLiquid, 0});
		}
	}
	level->rivers.Add(0, 0, std::make_shared<gmx::liquid::Surface>(std::array{0.0, 0.0, 0.0}, std::move(made)));
	level->liquidBodies.push_back({0, -1, gmxmap::ContentsWater, 0, 0, 0, 0, 0, 50, 0, 0});
	const auto inside = [&](const gmx::math::Vector3d& p) { return std::abs(p.x) < 600 && std::abs(p.y) < 150 && p.z < height(p.x) && p.z > height(p.x) - 90; };

	const auto deep = [&](const gmx::math::Vector3d& p) { return std::abs(p.x) < 599.9 && std::abs(p.y) < 149.9 && p.z < height(p.x) - 0.1 && p.z > height(p.x) - 89.9; };

	std::mt19937 random(11);
	std::uniform_real_distribution<double> along(-800.0, 800.0), across(-300.0, 300.0), up(250.0, 650.0);
	int hits = 0, left = 0, all = 0;
	for (int i = 0; i < 20000; ++i)
	{
		const gmx::math::Vector3d start{along(random), across(random), up(random)}, delta = gmx::math::Vector3d{along(random), across(random), up(random)} - start;
		const auto hit = gmx::level::Trace(*level, start, delta, {}, gmxmap::ContentsWater);
		ASSERT_EQ(gmx::level::PointContents(*level, start) == gmxmap::ContentsWater, inside(start)) << i;
		ASSERT_EQ(hit.startSolid, inside(start)) << i;
		const auto at = [&](double t) { return inside(start + delta * t); };
		if (hit.allSolid)
		{
			++all;
			ASSERT_TRUE(at(0.5) && at(1.0)) << i;
		}
		else if (hit.startSolid)
		{
			++left;
			ASSERT_TRUE(at(hit.fractionLeftSolid * 0.98)) << i;
			ASSERT_FALSE(deep(start + delta * std::min(hit.fractionLeftSolid + 0.001, 1.0))) << i;
			ASSERT_EQ(hit.fraction, 1.0) << i;
		}
		else if (hit.fraction < 1.0)
		{
			++hits;
			ASSERT_FALSE(at(hit.fraction)) << i;
			ASSERT_EQ(hit.contents, gmxmap::ContentsWater) << i;
			// and it wasn't in it before
			for (double t = 0.0; t < hit.fraction; t += 0.02)
				ASSERT_FALSE(at(t)) << i << " " << t;
		}
		else
		{
			for (double t = 0.0; t <= 1.0; t += 0.02)
				ASSERT_FALSE(deep(start + delta * t)) << i << " " << t;
		}
	}
	EXPECT_GT(hits, 1000);
	EXPECT_GT(left, 1000);
	EXPECT_GT(all, 100);
}

TEST(LevelTrace, LiquidsGoWithWhatMovesThem)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	level->liquids = {gmx::liquid::Area(Shallow())};
	level->liquidCells.Make(level->liquids);
	// 2 to 500 it's drawn at, and 100 more at most
	level->liquidBodies = {{0, -1, gmxmap::ContentsWater, 0, 500.0, 200.0, 180.0, 100.0, 0.0, 1.0, 7}};
	level->liquidMoves = std::make_unique<gmx::liquid::Moves>(level->liquidBodies);
	const auto surface = [&] {
		const auto hit = gmx::level::Trace(*level, {0, 0, 900}, {0, 0, -800}, {}, gmxmap::ContentsWater);
		return hit.fraction < 1.0 ? 900.0 - 800.0 * hit.fraction : 0.0;
	};
	EXPECT_NEAR(surface(), 500.0, 0.1);
	level->liquidMoves->DrawnAt(7, -40.0);
	level->liquidMoves->Place(7, -115.0, 0.0);
	EXPECT_NEAR(surface(), 425.0, 0.1);
	EXPECT_EQ(gmx::level::PointContents(*level, {0, 0, 450}), 0u);
	EXPECT_EQ(gmx::level::PointContents(*level, {0, 0, 400}), gmxmap::ContentsWater);
	level->liquidMoves->Place(7, 200.0, 0.0);
	EXPECT_NEAR(surface(), 600.0, 0.1);
	// others' models are no business of it
	level->liquidMoves->Place(8, 0.0, 0.0);
	EXPECT_NEAR(surface(), 600.0, 0.1);
	// all the way down it isn't there, not even what's left over its bottom
	level->liquidMoves->Place(7, -220.0, 0.0);
	EXPECT_EQ(surface(), 0.0);
	EXPECT_EQ(gmx::level::PointContents(*level, {0, 0, 310}), 0u);
	gmx::liquid::Place place;
	EXPECT_FALSE(level->LiquidAt(0, 0, 310, place));
}

TEST(LevelTrace, LiquidsGoUnderAnother)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto deep = Shallow();
	deep.bottom = 100.0;
	level->liquids = {gmx::liquid::Area(Shallow()), gmx::liquid::Area(deep)};
	level->liquids[1].body = 1;
	level->liquidCells.Make(level->liquids);
	level->liquidBodies = {{0, -1, gmxmap::ContentsWater, 0, 500.0, 200.0, 180.0, 100.0, 0.0, 1.0, 7}, {0, -1, gmxmap::ContentsWater, 0, 500.0, 400.0, 0.0, 0.0, 0.0, 1.0, 0}};
	level->liquidMoves = std::make_unique<gmx::liquid::Moves>(level->liquidBodies);
	level->liquidMoves->Set(7, -150.0, 0.0);
	// the one that's let down has the nearer surface, but it's all in the other
	gmx::liquid::Place place;
	ASSERT_TRUE(level->LiquidAt(0, 0, 400, place));
	EXPECT_EQ(place.body, 1u);
	EXPECT_EQ(place.surface, 500.0);
	level->liquidMoves->Set(7, 100.0, 0.0);
	ASSERT_TRUE(level->LiquidAt(0, 0, 590, place));
	EXPECT_EQ(place.body, 0u);
}

TEST(LevelTrace, PointInsideTheCubeIsSolid)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	EXPECT_EQ(gmx::level::PointContents(*level, {10, 10, 10}), gmxmap::ContentsSolid);
	EXPECT_EQ(gmx::level::PointContents(*level, {10, 10, 70}), 0u);
}

TEST(LevelTrace, GroundHeightFollowsTheTriangles)
{
	auto level = MakeLevel();
	ASSERT_TRUE(level);
	auto height = level->GroundHeight(123.0, -456.0);
	ASSERT_TRUE(height);
	EXPECT_DOUBLE_EQ(*height, -100.0);
	EXPECT_FALSE(level->GroundHeight(9000.0, 0.0));
}

TEST(LevelTrace, StackedGroundsEachHaveTheirHeight)
{
	auto level = MakeLevel(false, gmx::level::VertexUse::Drawn, true);
	ASSERT_TRUE(level);
	EXPECT_EQ(level->heightmaps.size(), 2u);
	EXPECT_EQ(level->chunks.size(), 5u);
	EXPECT_DOUBLE_EQ(level->GroundHeight(100.0, 100.0).value_or(0.0), 2000.0);
	EXPECT_DOUBLE_EQ(level->GroundHeight(100.0, 100.0, 1000.0).value_or(0.0), -100.0);
	EXPECT_DOUBLE_EQ(level->GroundHeightNear(100.0, 100.0, 50.0).value_or(0.0), -100.0);
	// the upper ground's holes
	EXPECT_DOUBLE_EQ(level->GroundHeight(6000.0, 100.0).value_or(0.0), -100.0);
}

TEST(LevelTrace, StackedGroundsAreSolidToTheirDepth)
{
	auto level = MakeLevel(false, gmx::level::VertexUse::Drawn, true);
	ASSERT_TRUE(level);
	auto down = gmx::level::Trace(*level, {100, 100, 3000}, {0, 0, -4000}, {}, MaskSolid);
	EXPECT_NEAR(3000.0 - 4000.0 * down.fraction, 2000.0, 0.1);
	auto between = gmx::level::Trace(*level, {100, 100, 1500}, {0, 0, -4000}, {}, MaskSolid);
	EXPECT_NEAR(1500.0 - 4000.0 * between.fraction, -100.0, 0.1);
	auto up = gmx::level::Trace(*level, {100, 100, 1500}, {0, 0, 1000}, {}, MaskSolid);
	EXPECT_NEAR(1500.0 + 1000.0 * up.fraction, 1700.0, 0.1);
	EXPECT_TRUE(level->UnderGround({100, 100, 1800}));
	EXPECT_FALSE(level->UnderGround({100, 100, 1500}));
	EXPECT_TRUE(level->UnderGround({100, 100, -5000}));
	EXPECT_FALSE(level->UnderGround({6000, 100, 1800}));
}

TEST(LevelTrace, ShapesAloneTraceAsWholeVertices)
{
	auto whole = MakeLevel(true);
	auto shapes = MakeLevel(true, gmx::level::VertexUse::Shape);
	ASSERT_TRUE(whole && shapes);
	ASSERT_EQ(shapes->shapeVertices.size(), whole->shapeVertices.size());
	for (std::size_t v = 0; v < whole->shapeVertices.size(); ++v)
	{
		auto a = whole->Shape(v), b = shapes->Shape(v);
		EXPECT_EQ(std::memcmp(&a, &b, sizeof(a)), 0);
	}
	EXPECT_EQ(shapes->meshBounds.size(), whole->meshBounds.size());
	struct Ray
	{
		gmx::math::Vector3d start, delta, extents;
	};
	for (const auto& ray : {Ray{{1100, 1100, 500}, {0, 0, -1000}, {}}, Ray{{1100, 1100, 500}, {0, 0, -1000}, {16, 16, 16}},
			 Ray{{800, 1100, 45}, {400, 0, 0}, {}}, Ray{{32, 32, 200}, {0, 0, -200}, {}}})
	{
		auto a = gmx::level::Trace(*whole, ray.start, ray.delta, ray.extents, MaskSolid);
		auto b = gmx::level::Trace(*shapes, ray.start, ray.delta, ray.extents, MaskSolid);
		EXPECT_EQ(a.fraction, b.fraction);
		EXPECT_EQ(a.normal, b.normal);
	}
}

TEST(LevelTrace, MeshesComeBackAsTheMapHasThem)
{
	auto map = gmx::level::test::MakeMap(true);
	auto vertices = gmxmap::RecordsOf<gmxmap::Vertex>(map.lumps[gmxmap::VerticesLump].data);
	auto indices = gmxmap::RecordsOf<std::uint32_t>(map.lumps[gmxmap::IndicesLump].data);
	for (std::uint32_t v = 0; v < vertices.size(); ++v)
	{
		vertices[v].uv[0] = 1.5f * v;
		vertices[v].uv[1] = -2.25f * v;
		vertices[v].luxel[0] = 0.5f + v;
		vertices[v].luxel[1] = 3.75f + v;
		vertices[v].colour = 0xFF102030u + v;
		vertices[v].blend = 0x01020304u * (v + 1);
	}
	auto ramp = vertices;
	auto rampIndices = indices;
	// a LOD mesh of its own after the ramp's
	auto lodVertices = vertices;
	for (auto& vertex : lodVertices)
	{
		vertex.position[2] += 7.0f;
		vertex.colour ^= 0x00FFFF00u;
	}
	std::vector<std::uint32_t> lodIndices{3, 1, 0, 3, 2, 1};
	gmxmap::Mesh lod{};
	lod.vertexFirst = static_cast<std::uint32_t>(vertices.size());
	lod.vertexCount = 4;
	lod.indexFirst = static_cast<std::uint32_t>(indices.size());
	lod.indexCount = 6;
	vertices.insert(vertices.end(), lodVertices.begin(), lodVertices.end());
	indices.insert(indices.end(), lodIndices.begin(), lodIndices.end());
	map.lumps[gmxmap::VerticesLump].data = gmxmap::BytesOf(vertices);
	map.lumps[gmxmap::IndicesLump].data = gmxmap::BytesOf(indices);
	map.lumps[gmxmap::LodMeshesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Mesh>{lod});

	auto whole = gmx::level::Level::Load("test", map, gmx::level::LightRange::None, gmx::level::VertexUse::Drawn);
	auto shapes = gmx::level::Level::Load("test", map, gmx::level::LightRange::None, gmx::level::VertexUse::Shape);
	ASSERT_TRUE(whole && shapes);
	std::vector<gmxmap::Vertex> got;
	std::vector<std::uint16_t> gotIndices;
	auto narrow = [](const std::vector<std::uint32_t>& list) { return std::vector<std::uint16_t>(list.begin(), list.end()); };
	(*whole)->MeshGeometry(0, false, got, gotIndices);
	ASSERT_EQ(got.size(), ramp.size());
	EXPECT_EQ(std::memcmp(got.data(), ramp.data(), ramp.size() * sizeof(gmxmap::Vertex)), 0);
	EXPECT_EQ(gotIndices, narrow(rampIndices));
	(*whole)->MeshGeometry(0, true, got, gotIndices);
	ASSERT_EQ(got.size(), lodVertices.size());
	EXPECT_EQ(std::memcmp(got.data(), lodVertices.data(), lodVertices.size() * sizeof(gmxmap::Vertex)), 0);
	EXPECT_EQ(gotIndices, narrow(lodIndices));
	ASSERT_EQ((*whole)->lodMeshBounds.size(), 1u);
	EXPECT_EQ((*whole)->lodMeshBounds[0].max.z, 107.0);
	// the LOD mesh's vertices aren't kept as shapes
	EXPECT_EQ((*whole)->shapeVertices.size(), ramp.size());

	(*shapes)->MeshGeometry(0, false, got, gotIndices);
	EXPECT_TRUE(got.empty());
	EXPECT_EQ(gotIndices, narrow(rampIndices));
}

TEST(LevelTrace, RayLandsOnACollidingMesh)
{
	auto level = MakeLevel(true);
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {1100, 1100, 500}, {0, 0, -1000}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(500.0 - 1000.0 * hit.fraction, 50.0, 0.1);
	EXPECT_NEAR(hit.normal.y, -0.4472136, 1e-6);
	EXPECT_NEAR(hit.normal.z, 0.8944272, 1e-6);
	EXPECT_EQ(hit.material, 0u);
}

TEST(LevelTrace, BoxRestsOnACollidingMeshsSlope)
{
	auto level = MakeLevel(true);
	ASSERT_TRUE(level);
	auto hit = gmx::level::Trace(*level, {1100, 1100, 500}, {0, 0, -1000}, {16, 16, 16}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	// its corner on the plane: 16 up for the box's half height, 8 more for its half width up the slope
	EXPECT_NEAR(500.0 - 1000.0 * hit.fraction, 74.0, 0.1);
}

TEST(LevelTrace, BoxPassesJustOverACollidingMesh)
{
	auto level = MakeLevel(true);
	ASSERT_TRUE(level);
	// the slope reaches 58 under the box, whose bottom is at 64
	auto hit = gmx::level::Trace(*level, {900, 1100, 80}, {400, 0, 0}, {16, 16, 16}, MaskSolid);
	EXPECT_EQ(hit.fraction, 1.0);
	EXPECT_FALSE(hit.startSolid);
}

TEST(LevelTrace, CollidingMeshIsSolidBehindItsFront)
{
	auto level = MakeLevel(true);
	ASSERT_TRUE(level);
	// 5 under the front, into the mesh's side
	auto hit = gmx::level::Trace(*level, {800, 1100, 45}, {400, 0, 0}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(800.0 + 400.0 * hit.fraction, 1000.0, 0.1);
	EXPECT_NEAR(hit.normal.x, -1.0, 1e-6);
}

TEST(LevelTrace, LongCollidingMeshesAreHitInEveryRun)
{
	// a strip of 50 quads along x, each a unit higher than the one before: 100 triangles, several runs of them
	auto map = gmx::level::test::MakeMap();
	auto up = gmxmap::PackNormal(0.0f, 0.0f, 1.0f);
	std::vector<gmxmap::Vertex> vertices;
	std::vector<std::uint32_t> indices;
	constexpr int Quads = 50;
	for (int q = 0; q < Quads; ++q)
	{
		float x0 = 1000.0f + q * 20.0f, x1 = x0 + 20.0f, z = 10.0f + q;
		auto first = static_cast<std::uint32_t>(vertices.size());
		vertices.push_back({{x0, 1000, z}, up});
		vertices.push_back({{x1, 1000, z}, up});
		vertices.push_back({{x1, 1200, z}, up});
		vertices.push_back({{x0, 1200, z}, up});
		// clockwise from above
		for (std::uint32_t i : {0u, 3u, 2u, 0u, 2u, 1u})
			indices.push_back(first + i);
	}
	gmxmap::Mesh mesh{};
	mesh.vertexCount = static_cast<std::uint32_t>(vertices.size());
	mesh.indexCount = static_cast<std::uint32_t>(indices.size());
	mesh.flags = gmxmap::MeshCollides;
	map.lumps[gmxmap::VerticesLump].data = gmxmap::BytesOf(vertices);
	map.lumps[gmxmap::IndicesLump].data = gmxmap::BytesOf(indices);
	map.lumps[gmxmap::MeshesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Mesh>{mesh});
	gmxmap::Tile tile{};
	tile.pieceCount = 1;
	tile.meshCount = 1;
	tile.lodNode = gmxmap::NoIndex;
	tile.boundsMax[0] = 1000.0f + Quads * 20.0f;
	tile.boundsMax[1] = 1200.0f;
	tile.boundsMax[2] = 100.0f;
	map.lumps[gmxmap::TilesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Tile>{tile});
	auto loaded = gmx::level::Level::Load("test", std::move(map));
	ASSERT_TRUE(loaded.has_value()) << (loaded ? "" : loaded.error());
	const auto& level = **loaded;

	for (int q = 0; q < Quads; ++q)
	{
		double x = 1010.0 + q * 20.0;
		auto ray = gmx::level::Trace(level, {x, 1100, 500}, {0, 0, -1000}, {}, MaskSolid);
		ASSERT_LT(ray.fraction, 1.0) << "quad " << q;
		EXPECT_NEAR(500.0 - 1000.0 * ray.fraction, 10.0 + q, 0.1) << "quad " << q;
		// a short one just above it, as a particle's
		auto shortRay = gmx::level::Trace(level, {x, 1100, 12.0 + q}, {0, 0, -4}, {}, MaskSolid);
		ASSERT_LT(shortRay.fraction, 1.0) << "quad " << q;
		EXPECT_NEAR(12.0 + q - 4.0 * shortRay.fraction, 10.0 + q, 0.1) << "quad " << q;
		auto box = gmx::level::Trace(level, {x, 1100, 500}, {0, 0, -1000}, {4, 4, 4}, MaskSolid);
		ASSERT_LT(box.fraction, 1.0) << "quad " << q;
	}
}

TEST(LevelTrace, ContentOutsideItsTileIsFound)
{
	// tile 0's cube moved two tiles' worth of cells west, its bounds with it
	auto map = gmx::level::test::MakeMap();
	gmxmap::HullData data;
	for (int corner = 0; corner < 8; ++corner)
		data.vertices.push_back({{corner & 1 ? -9936.0f : -10000.0f, corner & 2 ? 64.0f : 0.0f, corner & 4 ? 64.0f : 0.0f}});
	data.planes = {{{1, 0, 0}, -9936, 0}, {{-1, 0, 0}, 10000, 0}, {{0, 1, 0}, 64, 0}, {{0, -1, 0}, 0, 0}, {{0, 0, 1}, 64, 0},
		{{0, 0, -1}, 0, 0}};
	map.lumps[gmxmap::HullDataLump].data = gmxmap::WriteHullData(data);
	gmxmap::Tile tile{};
	tile.pieceCount = 1;
	tile.lodNode = gmxmap::NoIndex;
	tile.boundsMin[0] = -10000.0f;
	tile.boundsMax[0] = -9936.0f;
	tile.boundsMax[1] = tile.boundsMax[2] = 64.0f;
	map.lumps[gmxmap::TilesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Tile>{tile});
	auto loaded = gmx::level::Level::Load("test", std::move(map));
	ASSERT_TRUE(loaded.has_value()) << (loaded ? "" : loaded.error());
	const auto& level = **loaded;

	auto hit = gmx::level::Trace(level, {-9968, 32, 200}, {0, 0, -200}, {}, MaskSolid);
	ASSERT_LT(hit.fraction, 1.0);
	EXPECT_NEAR(200.0 - 200.0 * hit.fraction, 64.0, 0.1);
	EXPECT_EQ(gmx::level::PointContents(level, {-9968, 32, 32}), gmxmap::ContentsSolid);
	// and once from a box reaching over both cells
	int found = 0;
	level.ForEachTileTouching({{-20000, -10, -10}, {100, 100, 100}}, [&](const gmxmap::Tile&) { ++found; });
	EXPECT_EQ(found, 1);
	EXPECT_EQ(gmx::level::PointContents(level, {32, 32, 32}), 0u);
}

// A map gmxbsp wrote, from GMX_LEVEL_TEST_MAP. Skipped without it
TEST(LevelTrace, CompiledMapLoadsAndTraces)
{
	std::string path;
#ifdef _WIN32
	char* value = nullptr;
	std::size_t length = 0;
	if (_dupenv_s(&value, &length, "GMX_LEVEL_TEST_MAP") == 0 && value)
		path = value;
	std::free(value);
#else
	if (const char* value = std::getenv("GMX_LEVEL_TEST_MAP"))
		path = value;
#endif
	if (path.empty())
		GTEST_SKIP() << "GMX_LEVEL_TEST_MAP isn't set";
	std::ifstream file(path, std::ios::binary);
	ASSERT_TRUE(file);
	std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

	ASSERT_TRUE(gmxmap::HasDirectory(data.data(), data.size()));
	gmxmap::Map map;
	std::string error;
	ASSERT_TRUE(gmxmap::Load(data.data(), data.size(), map, &error)) << error;
	auto level = gmx::level::Level::Load("test", map);
	ASSERT_TRUE(level.has_value()) << level.error();
	EXPECT_FALSE((*level)->tiles.empty());

	// down onto whatever is under the origin, then a player's hull across the map
	auto hit = gmx::level::Trace(**level, {0, -256, 4096}, {0, 0, -8192}, {}, MaskSolid);
	EXPECT_LT(hit.fraction, 1.0);
	std::printf("down from (0 -256 4096): stops at z %.3f, normal %.3f %.3f %.3f, material %s\n", 4096.0 - 8192.0 * hit.fraction,
		hit.normal.x, hit.normal.y, hit.normal.z, (*level)->MaterialName(hit.material).c_str());
	for (const auto& tile : (*level)->tiles)
	{
		auto bounds = (*level)->BoundsOf(tile);
		std::printf("tile %d %d %d: %u meshes, %u pieces, %u instances, bounds %.0f %.0f %.0f to %.0f %.0f %.0f\n", tile.index[0],
			tile.index[1], tile.index[2], tile.meshCount, tile.pieceCount, tile.instanceCount, bounds.min.x, bounds.min.y, bounds.min.z,
			bounds.max.x, bounds.max.y, bounds.max.z);
	}

	// the same with the meshes' trees as without
	const double groundZ = 4096.0 - 8192.0 * hit.fraction;
	auto& mutableLevel = const_cast<gmx::level::Level&>(**level);
	std::vector<std::uint32_t> savedRoots;
	std::vector<std::uint32_t> savedSliverRoots;
	struct Probe
	{
		gmx::math::Vector3d start, delta, extents;
		gmx::level::TraceResult bvhHit;
	};
	std::vector<Probe> probes;
	probes.reserve(300);
	std::uint64_t rng = 0x9e3779b97f4a7c15ull;
	auto nextUnit = [&] {
		rng ^= rng >> 12;
		rng ^= rng << 25;
		rng ^= rng >> 27;
		return static_cast<double>((rng * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
	};
	for (int i = 0; i < 300; ++i)
	{
		gmx::math::Vector3d start{nextUnit() * 6000.0, nextUnit() * 6000.0, groundZ + 200.0 + nextUnit() * 400.0};
		gmx::math::Vector3d delta = i < 100
			? gmx::math::Vector3d{nextUnit() * 30000.0, nextUnit() * 30000.0, 20000.0 + nextUnit() * 20000.0}
			: gmx::math::Vector3d{nextUnit() * 1500.0, nextUnit() * 1500.0, -500.0 + nextUnit() * 500.0};
		gmx::math::Vector3d extents = i >= 200 ? gmx::math::Vector3d{16.0, 16.0, 36.0} : gmx::math::Vector3d{};
		probes.push_back({start, delta, extents, gmx::level::Trace(**level, start, delta, extents, MaskSolid)});
	}
	savedRoots.swap(mutableLevel.meshBvhRoots);
	savedSliverRoots.swap(mutableLevel.meshSliverBvhRoots);
	for (std::size_t i = 0; i < probes.size(); ++i)
	{
		auto ref = gmx::level::Trace(**level, probes[i].start, probes[i].delta, probes[i].extents, MaskSolid);
		EXPECT_EQ(probes[i].bvhHit.startSolid, ref.startSolid) << "probe " << i;
		EXPECT_EQ(probes[i].bvhHit.allSolid, ref.allSolid) << "probe " << i;
		EXPECT_EQ(probes[i].bvhHit.contents, ref.contents) << "probe " << i;
		if (!ref.startSolid)
		{
			EXPECT_NEAR(probes[i].bvhHit.fraction, ref.fraction, 1e-9) << "probe " << i;
		}
		else
		{
			EXPECT_NEAR(probes[i].bvhHit.fractionLeftSolid, ref.fractionLeftSolid, 1e-9) << "probe " << i;
			if (std::abs(probes[i].bvhHit.fraction - ref.fraction) > 1e-9)
			{
				// a hit nearer than where it gets out is only reset by a triangle after it
				EXPECT_LE(std::min(probes[i].bvhHit.fraction, ref.fraction), ref.fractionLeftSolid + 1e-9) << "probe " << i;
			}
		}
	}
	savedRoots.swap(mutableLevel.meshBvhRoots);
	savedSliverRoots.swap(mutableLevel.meshSliverBvhRoots);
}
