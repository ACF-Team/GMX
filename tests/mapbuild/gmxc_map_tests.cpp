#include "gmxc_convex.h"
#include "gmxc_map.h"
#include "gmxc_moved_ground.h"

#include "editor/import_map.h"
#include "editor/import_shape.h"
#include "editor/map_file.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>

using namespace gmx::editor;
using gmx::math::Matrix3x4d;
using gmx::math::Vector3d;
using gmxc::MapSource;
using hammermesh::MeshData;

namespace
{
	/// Hammer's sides of a block: top, bottom, left, right, back and front
	std::string BoxText(int id, const Vector3d& low, const Vector3d& high, std::string_view material = "dev/a", std::string_view topMore = "")
	{
		const std::array<std::array<Vector3d, 3>, 6> planes{{
			{{{low.x, high.y, high.z}, {high.x, high.y, high.z}, {high.x, low.y, high.z}}},
			{{{low.x, low.y, low.z}, {high.x, low.y, low.z}, {high.x, high.y, low.z}}},
			{{{low.x, high.y, high.z}, {low.x, low.y, high.z}, {low.x, low.y, low.z}}},
			{{{high.x, high.y, low.z}, {high.x, low.y, low.z}, {high.x, low.y, high.z}}},
			{{{high.x, high.y, high.z}, {low.x, high.y, high.z}, {low.x, high.y, low.z}}},
			{{{high.x, low.y, low.z}, {low.x, low.y, low.z}, {low.x, low.y, high.z}}},
		}};
		auto text = std::format("solid {{ \"id\" \"{}\"\n", id);
		for (std::size_t s = 0; s < planes.size(); ++s)
		{
			text += std::format("side {{ \"id\" \"{}\" \"plane\" \"", id * 10 + static_cast<int>(s));
			for (const auto& p : planes[s])
				text += std::format("({} {} {}) ", p.x, p.y, p.z);
			text.pop_back();
			text += std::format("\" \"material\" \"{}\" \"uaxis\" \"[{} 7] 0.25\" \"vaxis\" \"[{} -3] 0.5\" \"lightmapscale\" \"32\" {} }}\n", material,
				s == 2 || s == 3 ? "0 1 0" : "1 0 0", s < 2 ? "0 -1 0" : "0 0 -1", s ? "" : topMore);
		}
		return text + "}\n";
	}
	std::string World(std::string_view inside) { return std::format("world {{ \"id\" \"1\" \"classname\" \"worldspawn\" \"skyname\" \"sky\"\n{} }}\n", inside); }

	class GmxcMap : public testing::Test
	{
	protected:
		void SetUp() override
		{
			folder_ = std::filesystem::temp_directory_path() / std::format("gmxc_map_{}", testing::UnitTest::GetInstance()->current_test_info()->name());
			std::filesystem::remove_all(folder_);
			std::filesystem::create_directories(folder_);
		}
		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder_, error);
		}

		std::unique_ptr<MapSource> Open(const Table& objects, const Section& settings = {})
		{
			const auto path = folder_ / std::format("m{}.gmxmap", ++count_);
			MapFile file(path);
			const auto saved = file.Save(objects, settings);
			EXPECT_TRUE(saved) << saved.error();
			std::string error;
			auto map = MapSource::Open(path.string(), error);
			EXPECT_TRUE(map) << error;
			return map;
		}
		std::unique_ptr<MapSource> OpenText(std::string_view text)
		{
			const auto map = ImportMap(text, {});
			EXPECT_TRUE(map) << map.error();
			return map ? Open(map->objects, map->settings) : nullptr;
		}

		std::filesystem::path folder_;
		int count_ = 0;
	};

	Object With(Shape shape, Id id = Id::New())
	{
		Object object;
		object.id = id;
		object.shape = std::move(shape);
		return object;
	}
	Object With(Shape shape, Settings settings)
	{
		auto object = With(std::move(shape));
		object.settings = std::make_shared<const Settings>(std::move(settings));
		return object;
	}
	Table TableOf(std::vector<Object> objects)
	{
		Table table;
		for (auto& object : objects)
			table.Put(std::make_shared<const Object>(std::move(object)));
		return table;
	}

	/// Around its origin, its corners' numbers x, y and z in bits
	MeshData Box(const Vector3d& half)
	{
		MeshData mesh;
		mesh.materials = {"dev/a"};
		for (unsigned i = 0; i < 8; ++i)
			mesh.positions.push_back({i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y, i & 4 ? half.z : -half.z});
		constexpr std::uint32_t faces[6][4] = {{0, 4, 5, 1}, {3, 7, 6, 2}, {2, 6, 4, 0}, {1, 5, 7, 3}, {4, 6, 7, 5}, {0, 1, 3, 2}};
		for (const auto& face : faces)
		{
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(4);
			for (auto corner : face)
				mesh.cornerVerts.push_back(corner);
		}
		mesh.defaultMapping = {hammermesh::BrushMapping, {1, 0, 0, 5}, {0, -1, 0, 6}, {0.25f, 0.5f}, 0};
		RebuildEdges(mesh);
		return mesh;
	}
	MeshPtr Pointer(MeshData mesh)
	{
		RebuildEdges(mesh);
		return std::make_shared<const MeshData>(std::move(mesh));
	}

	Vector3d PointOf(const gmxc::MapPoint& p) { return {p[0], p[1], p[2]}; }
	Vector3d NormalOf(const gmxc::MapSide& side)
	{
		const auto normal = Cross(PointOf(side.plane[2]) - PointOf(side.plane[0]), PointOf(side.plane[1]) - PointOf(side.plane[0]));
		return normal / Length(normal);
	}
	double TexelAt(const gmxc::MapSide& side, int k, const Vector3d& at)
	{
		return (side.axes[k][0] * at.x + side.axes[k][1] * at.y + side.axes[k][2] * at.z) / side.scale[k] + side.axes[k][3];
	}
	std::string Value(const gmxc::MapKeys& keys, std::string_view key)
	{
		const auto place = std::ranges::find_if(keys, [&](const auto& each) { return each.first == key; });
		return place != keys.end() ? place->second : "(none)";
	}

	/// All there's to compile, in its order
	std::string Everything(MapSource& map)
	{
		std::string text;
		const auto put = [&](const gmxc::MapBrush& brush) {
			for (const auto& side : brush.sides)
			{
				text += std::format("side {} {} {}", side.material, side.id, side.lightmapScale);
				for (const auto& p : side.plane)
					text += std::format(" {} {} {}", p[0], p[1], p[2]);
			}
		};
		for (std::size_t i = 0; i < map.EntityCount(); ++i)
		{
			const auto entity = map.TakeEntity(i);
			for (const auto* keys : {&entity.keys, &entity.outputs})
			{
				for (const auto& [key, value] : *keys)
					text += key + " " + value + "\n";
			}
			std::ranges::for_each(entity.brushes, put);
		}
		for (std::size_t i = 0; i < map.SolidCount(); ++i)
			std::ranges::for_each(map.TakeSolid(i).brushes, put);
		const auto curves = map.TakeCurves();
		const auto look = [](const hammermesh::Curve& curve) { return std::format("at {} of {}\n", curve.data.points[0].position[0], curve.data.points[0].radius); };
		for (const auto& curve : curves)
		{
			text += std::format("curve {} {}", curve.id, look(curve));
			// two alike can change places
			for (const auto& [key, value] : curve.settings)
				text += key + " " + (key == "bevelobject" ? look(curves.at(std::stoul(value) - 1)) : value + "\n");
		}
		return text;
	}
}

TEST_F(GmxcMap, BrushComesBack)
{
	auto map = OpenText(World(BoxText(2, {-32, 0, 64}, {96, 48, 80})));
	ASSERT_EQ(map->SolidCount(), 1u);
	EXPECT_EQ(Value(map->World(), "skyname"), "sky");
	const auto solid = map->TakeSolid(0);
	EXPECT_TRUE(solid.meshes.empty());
	ASSERT_EQ(solid.brushes.size(), 1u);
	const auto& brush = solid.brushes[0];
	EXPECT_TRUE(brush.drawn);
	ASSERT_EQ(brush.sides.size(), 6u);
	const Vector3d normals[] = {{0, 0, 1}, {0, 0, -1}, {-1, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
	const double dists[] = {80, -64, 32, 96, 48, 0};
	for (std::size_t s = 0; s < 6; ++s)
	{
		const auto& side = brush.sides[s];
		EXPECT_EQ(NormalOf(side), normals[s]) << s;
		for (const auto& p : side.plane)
			EXPECT_EQ(Dot(PointOf(p), normals[s]), dists[s]) << s;
		EXPECT_EQ(side.material, "dev/a");
		EXPECT_EQ(side.lightmapScale, 32);
	}
	// whole textures may be left out
	const Vector3d at(10, 20, 80);
	EXPECT_NEAR(std::remainder(TexelAt(brush.sides[0], 0, at) - (10 / 0.25 + 7), MostTexels), 0.0, 1e-6);
	EXPECT_NEAR(std::remainder(TexelAt(brush.sides[0], 1, at) - (-20 / 0.5 - 3), MostTexels), 0.0, 1e-6);
}

TEST_F(GmxcMap, OrderIsByPlaceNotId)
{
	std::vector<Object> objects;
	std::vector<CurvePtr> curves;
	for (int i = 0; i < 40; ++i)
	{
		auto box = With(Pointer(Box({8, 8, 8.0 + i})));
		// some in one place
		box.placement.origin = {(i * 7 % 13) * 20000.0, (i * 5 % 4) * -9000.0, 0};
		objects.push_back(box);

		Entity entity{"info_target", {{"targetname", std::format("t{}", i)}}, {}};
		auto point = With(Shape());
		point.entity = std::make_shared<const Entity>(entity);
		point.placement.origin = {i % 5 * 100.0, 0, 0};
		objects.push_back(point);

		hammermesh::CurveData data;
		data.materials = {"dev/a"};
		data.splines = {{0, 2, 0, 0, 0, 12}};
		for (double x : {0.0, 64.0})
		{
			hammermesh::CurvePoint p{};
			p.position[0] = x;
			p.radius = static_cast<float>(1 + i % 3);
			data.points.push_back(p);
		}
		auto curve = With(std::make_shared<const Curve>(std::move(data)));
		curve.placement.origin = {i % 7 * 50000.0, 0, 0};
		objects.push_back(curve);
	}
	for (std::size_t i = 5; i < objects.size(); i += 9)
	{
		const auto settings = Settings{{"bevelmode", "1"}, {"bevelobject", objects[i - 3].id.Text()}};
		objects[i].settings = std::make_shared<const Settings>(settings);
	}
	auto others = objects;
	std::map<std::string, Id> to;
	for (auto& object : others)
	{
		const auto id = Id::New();
		to[object.id.Text()] = id;
		object.id = id;
	}
	for (auto& object : others)
	{
		if (object.settings)
			object.settings = std::make_shared<const Settings>(Settings{{"bevelmode", "1"}, {"bevelobject", to.at((*object.settings)[1].second).Text()}});
	}
	const auto a = Everything(*Open(TableOf(objects))), b = Everything(*Open(TableOf(others)));
	EXPECT_GT(a.size(), 3000u);
	EXPECT_EQ(a, b);
}

TEST_F(GmxcMap, EntitiesHaveTheirKeysOutputsAndBrushes)
{
	auto map = OpenText(World(BoxText(2, {0, 0, 0}, {64, 64, 16})) +
		"entity { \"id\" \"5\" \"classname\" \"func_door\" \"speed\" \"100\" \"origin\" \"-1000000 32 0.125\" connections { \"OnOpen\" \"a,FireUser1,,0.5,-1\" }\n" +
		BoxText(6, {-1000008, 0, 0}, {-1000000, 64, 100}) + BoxText(7, {-1000000, 0, 0}, {-999992, 64, 100}, "dev/b") + "}\n" +
		"entity { \"id\" \"8\" \"classname\" \"info_overlay\" \"sides\" \"20 25\" \"origin\" \"1 2 3\" \"angles\" \"0 90 0\" }\n" +
		"entity { \"id\" \"9\" \"classname\" \"logic_relay\" \"origin\" \"5 5 5\" connections { \"OnTrigger\" \"b\x1bRunCode\x1bprint(1,2)\x1b" "0\x1b" "3\" } }\n");
	ASSERT_EQ(map->EntityCount(), 3u);
	std::map<std::string, gmxc::MapEntity> entities;
	for (std::size_t i = 0; i < 3; ++i)
	{
		const auto name = map->EntityClass(i);
		entities[name] = map->TakeEntity(i);
		EXPECT_GT(std::stoi(Value(entities[name].keys, "id")), 0);
	}
	const auto& door = entities["func_door"];
	EXPECT_EQ(Value(door.keys, "origin"), "-1000000 32 0.125");
	EXPECT_EQ(Value(door.keys, "speed"), "100");
	ASSERT_EQ(door.outputs.size(), 1u);
	EXPECT_EQ(door.outputs[0].second, "a,FireUser1,,0.5,-1");
	ASSERT_EQ(door.brushes.size(), 2u);
	EXPECT_EQ(door.brushes[0].sides.size(), 6u);
	EXPECT_EQ(door.brushes[1].sides[0].material, "dev/b");
	EXPECT_EQ(door.brushes[0].sides[2].plane[0][0], -1000008);
	EXPECT_EQ(entities["logic_relay"].outputs[0].second, "b\x1bRunCode\x1bprint(1,2)\x1b" "0\x1b" "3");
	EXPECT_EQ(Value(entities["info_overlay"].keys, "angles"), "0 90 0");

	const auto solid = map->TakeSolid(0);
	ASSERT_EQ(solid.brushes.size(), 1u);
	const auto& sides = solid.brushes[0].sides;
	EXPECT_NE(sides[0].id, 0);
	EXPECT_NE(sides[5].id, 0);
	EXPECT_EQ(sides[1].id, 0);
	EXPECT_EQ(Value(entities["info_overlay"].keys, "sides"), std::format("{} {}", sides[0].id, sides[5].id));
}

TEST_F(GmxcMap, HiddenThingsAreLeftOut)
{
	auto shown = With(Pointer(Box({8, 8, 8})));
	auto hidden = shown;
	hidden.id = Id::New();
	hidden.hidden = true;
	Object outer, inner;
	outer.id = Id::New();
	outer.hidden = true;
	inner.id = Id::New();
	inner.folder = outer.id;
	auto inside = shown;
	inside.id = Id::New();
	inside.folder = inner.id;

	hammermesh::CurveData line;
	line.splines = {{0, 2, 0, 0, 0, 12}};
	line.points.resize(2);
	line.points[1].position[0] = 64;
	const auto curve = std::make_shared<const Curve>(line);
	auto profile = With(curve, Settings{{"extrude", "5"}});
	profile.hidden = true;
	auto unused = profile;
	unused.id = Id::New();
	const auto road = With(curve, Settings{{"bevelmode", "1"}, {"bevelobject", profile.id.Text()}});

	auto map = Open(TableOf({shown, hidden, outer, inner, inside, profile, unused, road}));
	EXPECT_EQ(map->SolidCount(), 1u);
	const auto curves = map->TakeCurves();
	ASSERT_EQ(curves.size(), 2u);
	const auto& made = curves[0].settings.empty() ? curves[1] : curves[0];
	const auto& named = curves[0].settings.empty() ? curves[0] : curves[1];
	EXPECT_TRUE(named.settings.empty());
	EXPECT_EQ(Value(made.settings, "bevelobject"), std::to_string(named.id));
}

TEST_F(GmxcMap, MeshesCollideAsTheySay)
{
	auto dented = Box({32, 32, 32});
	dented.positions.Set(7, {8, 8, 8});
	auto coloured = Box({32, 32, 32});
	coloured.SetColour(0, {{255, 0, 0, 255}});
	const auto solidOf = [&](Object object) {
		auto map = Open(TableOf({std::move(object)}));
		EXPECT_EQ(map->SolidCount(), 1u);
		return map->TakeSolid(0);
	};

	auto solid = solidOf(With(Pointer(dented)));
	EXPECT_TRUE(solid.brushes.empty());
	ASSERT_EQ(solid.meshes.size(), 1u);
	EXPECT_EQ(solid.meshes[0].mesh.collision, hammermesh::CollisionFull);

	// a piece, and its faces as they are
	solid = solidOf(With(Pointer(coloured)));
	ASSERT_EQ(solid.brushes.size(), 1u);
	EXPECT_FALSE(solid.brushes[0].drawn);
	ASSERT_EQ(solid.meshes.size(), 1u);
	EXPECT_EQ(solid.meshes[0].mesh.collision, hammermesh::CollisionNone);

	solid = solidOf(With(Pointer(Box({32, 32, 32})), Settings{{"collision", "full"}}));
	EXPECT_TRUE(solid.brushes.empty());
	ASSERT_EQ(solid.meshes.size(), 1u);
	EXPECT_EQ(solid.meshes[0].mesh.collision, hammermesh::CollisionFull);

	solid = solidOf(With(Pointer(dented), Settings{{"collision", "simplified"}}));
	ASSERT_EQ(solid.meshes.size(), 1u);
	EXPECT_EQ(solid.meshes[0].mesh.collision, hammermesh::CollisionSimplified);
	EXPECT_FALSE(solid.meshes[0].mesh.collisionMesh.Empty());
}

TEST_F(GmxcMap, DisplacementsAreGrids)
{
	std::string rows[3];
	for (int i = 0; i < 5; ++i)
	{
		rows[0] += std::format("\"row{}\" \"0 0 1 0 0 1 0 0 1 0 0 1 0 0 1\"\n", i);
		rows[1] += std::format("\"row{}\" \"0 {} 0 0 0\"\n", i, i * 3);
		rows[2] += std::format("\"row{}\" \"{} 0 0 0 0\"\n", i, i * 20);
	}
	auto map = OpenText(World(BoxText(2, {0, 0, -16}, {256, 256, 0}, "dev/a",
		std::format("dispinfo {{ \"power\" \"2\" \"startposition\" \"[0 0 0]\" normals {{ {} }} distances {{ {} }} alphas {{ {} }} }}", rows[0], rows[1], rows[2]))));
	const auto solid = map->TakeSolid(0);
	EXPECT_TRUE(solid.brushes.empty());
	EXPECT_TRUE(solid.meshes.empty());
	ASSERT_EQ(solid.displacements.size(), 1u);
	const auto& displacement = solid.displacements[0];
	EXPECT_EQ(displacement.power, 2);
	ASSERT_EQ(displacement.points.size(), 25u);
	EXPECT_EQ(PointOf(displacement.points[0]), Vector3d(0, 0, 0));
	EXPECT_EQ(displacement.points[4 * 5 + 1][2], 12);
	EXPECT_EQ(displacement.alphas[4 * 5], 80);
	for (std::size_t p = 0; p < 25; ++p)
		EXPECT_NEAR(std::remainder(displacement.texels[p][0] - (displacement.points[p][0] / 0.25 + 7), MostTexels), 0.0, 0.01);
}

TEST_F(GmxcMap, InstancingPlacesItsModel)
{
	const Settings faces{{"collision", "full"}, {"instancing", "faces"}, {"instancemodel", "models/a.mdl"}, {"instancesolid", "0"}, {"instancescalefade", "2 100 200"}};
	auto object = With(Pointer(Box({32, 32, 32})), faces);
	object.placement.origin = {1000, 0, 0};
	auto solid = Open(TableOf({object}))->TakeSolid(0);
	ASSERT_EQ(solid.meshes.size(), 1u);
	const auto& copies = solid.meshes[0].mesh.instancing;
	ASSERT_TRUE(solid.meshes[0].mesh.hasInstancing);
	ASSERT_EQ(copies.instances.size(), 6u);
	EXPECT_FALSE(copies.solid);
	EXPECT_EQ(copies.fadeMax, 200.0f);
	EXPECT_EQ(copies.instances[4].scale, 2.0f);
	// the top's
	EXPECT_EQ(copies.instances[4].origin[0], 1000.0);
	EXPECT_EQ(copies.instances[4].origin[2], 32.0);
	EXPECT_NEAR(copies.instances[4].angles[0], 0.0f, 1e-4f);
	EXPECT_NEAR(copies.instances[4].angles[2], 0.0f, 1e-4f);
}

TEST_F(GmxcMap, SaysWhyItCantBeRead)
{
	std::string error;
	EXPECT_FALSE(MapSource::Open((folder_ / "none.gmxmap").string(), error));
	EXPECT_TRUE(error.starts_with("none.gmxmap")) << error;

	Open(TableOf({With(Pointer(Box({8, 8, 8})))}));
	std::filesystem::remove_all(folder_ / "m1");
	EXPECT_FALSE(MapSource::Open((folder_ / "m1.gmxmap").string(), error));
	EXPECT_EQ(error, "m1 is missing");
}

TEST(GmxcConvex, TurnedAndScaledBrushKeepsItsTexture)
{
	const auto mesh = Box({32, 16, 8});
	Matrix3x4d matrix;
	const double c = std::cos(0.7), s = std::sin(0.7);
	matrix.SetColumn(0, Vector3d(c, s, 0) * 2.0);
	matrix.SetColumn(1, Vector3d(-s, c, 0));
	matrix.SetColumn(2, Vector3d(0, 0, 1) * 3.0);
	matrix.SetOrigin({100, -50, 7});
	const auto parts = gmxc::PartsOf(mesh);
	ASSERT_EQ(parts.size(), 1u);
	gmxc::FaceList faces;
	for (double mirror : {1.0, -1.0})
	{
		matrix.SetColumn(2, matrix.Column(2) * mirror);
		const auto brush = gmxc::BrushOf(mesh, parts[0], matrix, faces);
		ASSERT_TRUE(brush);
		EXPECT_TRUE(brush->drawn);
		ASSERT_EQ(brush->sides.size(), 6u);
		for (std::size_t f = 0; f < 6; ++f)
		{
			// facing out
			EXPECT_GT(Dot(NormalOf(brush->sides[f]), PointOf(brush->sides[f].plane[0]) - matrix.Origin()), 0.0);
			for (std::uint32_t k = 0; k < 4; ++k)
			{
				const auto& own = mesh.positions[mesh.cornerVerts[mesh.FaceStart(static_cast<std::uint32_t>(f)) + k]];
				double u, v;
				BrushTexel(mesh.defaultMapping, &own.x, u, v);
				const auto at = VectorTransform({own.x, own.y, own.z}, matrix);
				EXPECT_NEAR(TexelAt(brush->sides[f], 0, at), u, 1e-3);
				EXPECT_NEAR(TexelAt(brush->sides[f], 1, at), v, 1e-3);
			}
		}
	}
}

TEST(GmxcConvex, HullIsAroundEveryPoint)
{
	MeshData mesh;
	for (int i = 0; i < 200; ++i)
		mesh.positions.push_back({std::sin(i * 1.7) * 100, std::cos(i * 2.3) * 50, std::sin(i * 0.9 + 1) * 80});
	const auto hull = gmxc::HullOf(mesh);
	ASSERT_GT(hull.FaceCount(), 8u);
	EXPECT_EQ(hull.FaceCount(), 2 * hull.VertexCount() - 4);
	for (std::uint32_t f = 0; f < hull.FaceCount(); ++f)
	{
		Vector3d p[3];
		for (std::uint32_t k = 0; k < 3; ++k)
		{
			const auto& at = hull.positions[hull.cornerVerts[f * 3 + k]];
			p[k] = {at.x, at.y, at.z};
		}
		auto normal = Cross(p[2] - p[0], p[1] - p[0]);
		normal /= Length(normal);
		for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			EXPECT_LE(Dot(normal, Vector3d(mesh.positions[v].x, mesh.positions[v].y, mesh.positions[v].z) - p[0]), 1e-4);
	}

	MeshData flat;
	for (int i = 0; i < 9; ++i)
		flat.positions.push_back({i % 3 * 8.0, i / 3 * 8.0, 5.0});
	EXPECT_TRUE(gmxc::HullOf(flat).Empty());
}

TEST(GmxcMovedGround, LastRowAfterWholeBands)
{
	// two bands of squares, and the last row on its own
	const std::uint32_t across = 40, down = 2 * MovedGround::Rows + 1;
	MovedGround moved(across, down);
	const auto point = [&](std::uint32_t x, std::uint32_t y) { return static_cast<std::size_t>(y) * across + x; };
	// a road on it presses a square that starts in the row before
	moved.Mark(point(5, down - 2), 3);
	EXPECT_TRUE(moved.Since(1, 5, 5, 3));
	EXPECT_FALSE(moved.Since(1, 5, 5, 4));
	EXPECT_FALSE(moved.Since(2, 5, 5, 3));
	moved.Mark(point(39, down - 1), 4);
	EXPECT_TRUE(moved.Since(2, 39, 39, 4));
	EXPECT_FALSE(moved.Since(2, 5, 5, 4));
	// the next block's first column is a corner of this one's last squares
	EXPECT_TRUE(moved.Since(2, 31, 31, 4));
}
